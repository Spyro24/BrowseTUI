#include "net/http1.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "net/text.hpp"

namespace btui::net {
namespace {

using Clock = std::chrono::steady_clock;

Error make_err(ErrorCode code, std::string message) { return Error{code, std::move(message)}; }

// Short-lived DNS cache shared by the main fetch and resource workers. Many
// pages load a dozen CSS files and images from the same host; resolving the
// name for every connection is pure overhead.
struct CachedAddr {
  sockaddr_storage ss{};
  socklen_t len = 0;
  int family = AF_UNSPEC;
  int socktype = SOCK_STREAM;
  int protocol = 0;
};

struct DnsEntry {
  Clock::time_point expires;
  std::vector<CachedAddr> addrs;
};

std::mutex& dns_mutex() {
  static std::mutex m;
  return m;
}

std::map<std::string, DnsEntry>& dns_cache() {
  static std::map<std::string, DnsEntry> cache;
  return cache;
}

bool resolve_cached(const std::string& host, const std::string& port, std::vector<CachedAddr>& out,
                    std::string& err) {
  const std::string key = host + "\x1f" + port;
  const auto now = Clock::now();
  {
    std::lock_guard<std::mutex> lock(dns_mutex());
    auto& cache = dns_cache();
    auto it = cache.find(key);
    if (it != cache.end()) {
      if (it->second.expires > now && !it->second.addrs.empty()) {
        out = it->second.addrs;
        return true;
      }
      cache.erase(it);
    }
  }
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  const int gai = ::getaddrinfo(host.c_str(), port.c_str(), &hints, &res);
  if (gai != 0 || res == nullptr) {
    err = "could not resolve host '" + host + "': " + ::gai_strerror(gai);
    return false;
  }
  out.clear();
  for (addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
    if (ai->ai_addr == nullptr || ai->ai_addrlen > sizeof(sockaddr_storage)) continue;
    CachedAddr a;
    std::memcpy(&a.ss, ai->ai_addr, ai->ai_addrlen);
    a.len = ai->ai_addrlen;
    a.family = ai->ai_family;
    a.socktype = ai->ai_socktype;
    a.protocol = ai->ai_protocol;
    out.push_back(a);
  }
  ::freeaddrinfo(res);
  if (out.empty()) {
    err = "could not resolve host '" + host + "': no addresses";
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(dns_mutex());
    auto& cache = dns_cache();
    if (cache.size() >= 128) cache.clear();
    DnsEntry e;
    e.expires = now + std::chrono::seconds(60);
    e.addrs = out;
    cache[key] = std::move(e);
  }
  return true;
}

#if defined(__GLIBC__) && (defined(_GNU_SOURCE) || defined(__USE_GNU))
std::string sys_err(int e) {
  char buf[160];
  const char* s = ::strerror_r(e, buf, sizeof buf);
  return s != nullptr ? std::string(s) : "errno " + std::to_string(e);
}
#else
std::string sys_err(int e) {
  char buf[160];
  if (::strerror_r(e, buf, sizeof buf) != 0) return "errno " + std::to_string(e);
  return std::string(buf);
}
#endif

enum class Limit { None, Idle, Total };

// Tracks the two network deadlines: the idle timeout (reset on every
// successful read/write) and the total timeout for the whole fetch.
struct Deadline {
  Clock::time_point start;
  Clock::time_point last;
  int total_ms = 0;
  int idle_ms = 0;

  Deadline() : start(Clock::now()), last(start) {}
  void touch() { last = Clock::now(); }

  // Milliseconds until the next deadline (rounded up, capped at 60 s so
  // signals stay responsive). When already expired, returns 0 and sets *which.
  int wait_ms(Limit* which) const {
    const Clock::time_point now = Clock::now();
    const Clock::time_point t_total = start + std::chrono::milliseconds(total_ms);
    const Clock::time_point t_idle = last + std::chrono::milliseconds(idle_ms);
    const bool total_first = t_total <= t_idle;
    const Clock::time_point when = total_first ? t_total : t_idle;
    if (now >= when) {
      if (which != nullptr) *which = total_first ? Limit::Total : Limit::Idle;
      return 0;
    }
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(when - now).count();
    long long ms = (us + 999) / 1000;
    if (ms < 1) ms = 1;
    if (ms > 60000) ms = 60000;
    return static_cast<int>(ms);
  }
};

Error timeout_error(Limit which, int ms, const std::string& host) {
  if (which == Limit::Total) {
    return make_err(ErrorCode::Timeout, "timed out after " + std::to_string(ms) + " ms waiting for " + host);
  }
  return make_err(ErrorCode::Timeout, "timed out: no data from " + host + " for " + std::to_string(ms) + " ms");
}

// One TCP (optionally TLS) connection.
class Conn {
 public:
  Conn() = default;
  ~Conn() { close(); }
  Conn(const Conn&) = delete;
  Conn& operator=(const Conn&) = delete;

  // Resolves and connects. For https/wss a verified TLS session is set up.
  Error open(const Url& url, const RequestOptions& o, Deadline& dl);
  void close();

  // >0 bytes read, 0 on EOF, -1 on error (e filled).
  long read_some(char* out, size_t cap, Deadline& dl, const RequestOptions& o, Error& e);
  bool write_all(std::string_view data, Deadline& dl, const RequestOptions& o, Error& e);

  // True when an idle keep-alive connection has not been closed by the peer
  // and has no unread bytes waiting.
  bool healthy_idle() const {
    if (fd_ < 0) return false;
    if (ssl_ != nullptr && SSL_pending(ssl_) > 0) return false;
    pollfd p{fd_, POLLIN, 0};
    const int r = ::poll(&p, 1, 0);
    if (r < 0) return false;
    return r == 0;
  }

 private:
  Error run_tls(Deadline& dl, const RequestOptions& o);
  bool wait(short events, Deadline& dl, const RequestOptions& o, Error& e);

  int fd_ = -1;
  SSL_CTX* ctx_ = nullptr;
  SSL* ssl_ = nullptr;
  std::string host_;
};

void Conn::close() {
  if (ssl_ != nullptr) {
    SSL_free(ssl_);
    ssl_ = nullptr;
  }
  if (ctx_ != nullptr) {
    SSL_CTX_free(ctx_);
    ctx_ = nullptr;
  }
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
  }
}

bool Conn::wait(short events, Deadline& dl, const RequestOptions& o, Error& e) {
  for (;;) {
    Limit lim = Limit::None;
    const int ms = dl.wait_ms(&lim);
    if (lim != Limit::None) {
      e = timeout_error(lim, lim == Limit::Total ? o.total_timeout_ms : o.idle_timeout_ms, host_);
      return false;
    }
    pollfd p{fd_, events, 0};
    const int r = ::poll(&p, 1, ms);
    if (r > 0) return true;
    if (r == 0) continue;
    if (errno == EINTR) continue;
    e = make_err(ErrorCode::Io, "waiting for " + host_ + " failed: " + sys_err(errno));
    return false;
  }
}

Error Conn::run_tls(Deadline& dl, const RequestOptions& o) {
  ctx_ = SSL_CTX_new(TLS_client_method());
  if (ctx_ == nullptr) return make_err(ErrorCode::TlsHandshake, "TLS: could not create a context");
  SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION);
  SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER, nullptr);
  // System trust store, or SSL_CERT_FILE / SSL_CERT_DIR when set.
  SSL_CTX_set_default_verify_paths(ctx_);
  SSL_CTX_set_options(ctx_, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION);

  ssl_ = SSL_new(ctx_);
  if (ssl_ == nullptr) return make_err(ErrorCode::TlsHandshake, "TLS: could not create a connection");
  SSL_set_fd(ssl_, fd_);
  if (host_is_ip(host_)) {
    X509_VERIFY_PARAM* param = SSL_get0_param(ssl_);
    X509_VERIFY_PARAM_set1_ip_asc(param, host_.c_str());
  } else {
    SSL_set_tlsext_host_name(ssl_, host_.c_str());
    SSL_set1_host(ssl_, host_.c_str());
  }

  for (;;) {
    ERR_clear_error();
    const int r = SSL_connect(ssl_);
    if (r == 1) {
      dl.touch();
      const long vr = SSL_get_verify_result(ssl_);
      if (vr != X509_V_OK) {
        return make_err(ErrorCode::TlsCertificate, std::string("certificate verify failed: ") + X509_verify_cert_error_string(vr));
      }
      return Error{};
    }
    const int se = SSL_get_error(ssl_, r);
    if (se == SSL_ERROR_WANT_READ || se == SSL_ERROR_WANT_WRITE) {
      Error we;
      if (!wait(se == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, dl, o, we)) {
        if (we.code == ErrorCode::Timeout) we.message += " during the TLS handshake";
        return we;
      }
      continue;
    }
    const long vr = SSL_get_verify_result(ssl_);
    if (vr != X509_V_OK) {
      return make_err(ErrorCode::TlsCertificate, std::string("certificate verify failed: ") + X509_verify_cert_error_string(vr));
    }
    std::string detail = "TLS handshake with " + host_ + " failed";
    const unsigned long ec = ERR_get_error();
    if (ec != 0) {
      char buf[256];
      ERR_error_string_n(ec, buf, sizeof buf);
      detail += ": ";
      detail += buf;
    }
    return make_err(ErrorCode::TlsHandshake, detail);
  }
}

Error Conn::open(const Url& url, const RequestOptions& o, Deadline& dl) {
  close();
  host_ = url.host;
  if (host_.empty()) return make_err(ErrorCode::BadUrl, "URL has no host name");
  const bool tls = url.scheme == "https" || url.scheme == "wss";
  const int port = static_cast<int>(url.effective_port());
  if (port <= 0) return make_err(ErrorCode::BadUrl, "URL has no usable port");
  const std::string port_s = std::to_string(port);

  std::vector<CachedAddr> queue;
  std::string dns_err;
  if (!resolve_cached(host_, port_s, queue, dns_err)) return make_err(ErrorCode::Dns, dns_err);

  struct Attempt {
    int fd = -1;
    Clock::time_point started;
  };
  std::vector<Attempt> pending;
  size_t next_idx = 0;

  Error last = make_err(ErrorCode::Connect, "could not connect to " + host_ + ":" + port_s);
  // Tries the next resolved address without blocking. Returns 1 when connected
  // immediately, 0 when a non-blocking connect is in flight, -1 when the list
  // is exhausted.
  auto launch_one = [&]() -> int {
    while (next_idx < queue.size()) {
      const CachedAddr& ai = queue[next_idx++];
      const int fd = ::socket(ai.family, ai.socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, ai.protocol);
      if (fd < 0) {
        last = make_err(ErrorCode::Connect, "socket failed: " + sys_err(errno));
        continue;
      }
      if (::connect(fd, reinterpret_cast<const sockaddr*>(&ai.ss), ai.len) == 0) {
        fd_ = fd;
        return 1;
      }
      if (errno == EINPROGRESS) {
        pending.push_back(Attempt{fd, Clock::now()});
        return 0;
      }
      last = make_err(ErrorCode::Connect, "could not connect to " + host_ + ":" + port_s + ": " + sys_err(errno));
      ::close(fd);
    }
    return -1;
  };

  bool connected = false;
  int lr = launch_one();
  if (lr == 1) connected = true;
  // Happy-eyeballs style: a non-blocking connect is hedged with the next
  // address after 300 ms, so an unreachable address family cannot eat the
  // whole time budget while another address would have worked.
  constexpr auto kHedge = std::chrono::milliseconds(300);
  const auto connect_budget = std::chrono::milliseconds(std::max(1, o.connect_timeout_ms));
  Clock::time_point last_launch = Clock::now();
  while (!connected && lr != -1) {
    if (pending.empty()) {
      lr = launch_one();
      if (lr == 1) connected = true;
      else if (lr == 0) last_launch = Clock::now();
      continue;
    }
    const Clock::time_point now = Clock::now();
    // Drop attempts that used up their own connect timeout.
    for (auto it = pending.begin(); it != pending.end();) {
      if (now - it->started >= connect_budget) {
        ::close(it->fd);
        last = make_err(ErrorCode::Timeout, "timed out after " + std::to_string(o.connect_timeout_ms) +
                                               " ms connecting to " + host_ + ":" + port_s);
        it = pending.erase(it);
      } else {
        ++it;
      }
    }
    if (pending.empty()) continue;

    Limit lim = Limit::None;
    int ms = dl.wait_ms(&lim);
    if (lim != Limit::None) {
      last = timeout_error(lim, lim == Limit::Total ? o.total_timeout_ms : o.idle_timeout_ms, host_);
      last.message += " (connecting)";
      break;
    }
    for (const Attempt& a : pending) {
      const auto left = std::chrono::duration_cast<std::chrono::microseconds>(a.started + connect_budget - now).count();
      long long lms = (left + 999) / 1000;
      if (lms < 1) lms = 1;
      if (lms < ms) ms = static_cast<int>(lms);
    }
    if (next_idx < queue.size()) {
      const auto left = std::chrono::duration_cast<std::chrono::microseconds>(now - last_launch - kHedge).count();
      long long hms = left >= 0 ? 0 : (-left + 999) / 1000;
      if (hms < ms) ms = static_cast<int>(hms);
    }

    std::vector<pollfd> fds;
    fds.reserve(pending.size());
    for (const Attempt& a : pending) fds.push_back(pollfd{a.fd, POLLOUT, 0});
    const int pr = ::poll(fds.data(), fds.size(), ms);
    if (pr < 0) {
      if (errno == EINTR) continue;
      last = make_err(ErrorCode::Io, "waiting for " + host_ + ": " + sys_err(errno));
      break;
    }
    if (pr == 0) {
      // Time to hedge (launch the next address) or a deadline expired; both
      // are handled at the top of the loop.
      if (next_idx < queue.size() && Clock::now() - last_launch >= kHedge) {
        lr = launch_one();
        if (lr == 1) connected = true;
        else if (lr == 0) last_launch = Clock::now();
      }
      continue;
    }
    for (const pollfd& p : fds) {
      if (p.revents == 0) continue;
      auto it = std::find_if(pending.begin(), pending.end(), [&](const Attempt& a) { return a.fd == p.fd; });
      if (it == pending.end()) continue;
      int so_err = 0;
      socklen_t len = sizeof so_err;
      if (::getsockopt(p.fd, SOL_SOCKET, SO_ERROR, &so_err, &len) != 0) so_err = errno;
      if (so_err == 0) {
        fd_ = p.fd;
        connected = true;
        pending.erase(it);
        break;
      }
      last = make_err(ErrorCode::Connect, "could not connect to " + host_ + ":" + port_s + ": " + sys_err(so_err));
      ::close(p.fd);
      pending.erase(it);
    }
    if (!connected && pending.empty()) {
      lr = launch_one();
      if (lr == 1) connected = true;
      else if (lr == 0) last_launch = Clock::now();
    }
  }
  for (const Attempt& a : pending) ::close(a.fd);
  if (!connected) return last;
  dl.touch();

  if (tls) {
    const Error te = run_tls(dl, o);
    if (!te.ok()) {
      close();
      return te;
    }
  }
  return Error{};
}

long Conn::read_some(char* out, size_t cap, Deadline& dl, const RequestOptions& o, Error& e) {
  for (;;) {
    if (ssl_ == nullptr) {
      const ssize_t n = ::recv(fd_, out, cap, 0);
      if (n > 0) {
        dl.touch();
        return static_cast<long>(n);
      }
      if (n == 0) return 0;
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        if (!wait(POLLIN, dl, o, e)) return -1;
        continue;
      }
      e = make_err(ErrorCode::Io, "read from " + host_ + " failed: " + sys_err(errno));
      return -1;
    }
    errno = 0;
    const int n = SSL_read(ssl_, out, static_cast<int>(std::min<size_t>(cap, static_cast<size_t>(INT_MAX))));
    if (n > 0) {
      dl.touch();
      return n;
    }
    const int se = SSL_get_error(ssl_, n);
    if (se == SSL_ERROR_ZERO_RETURN) return 0;
    if (se == SSL_ERROR_WANT_READ) {
      if (!wait(POLLIN, dl, o, e)) return -1;
      continue;
    }
    if (se == SSL_ERROR_WANT_WRITE) {
      if (!wait(POLLOUT, dl, o, e)) return -1;
      continue;
    }
    if (se == SSL_ERROR_SYSCALL) {
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        if (!wait(POLLIN, dl, o, e)) return -1;
        continue;
      }
      if (n == 0 && errno == 0) return 0;  // peer closed without close_notify
      e = make_err(ErrorCode::Io, "read from " + host_ + " failed: " + sys_err(errno));
      return -1;
    }
    const unsigned long ec = ERR_get_error();
    std::string detail = "TLS read from " + host_ + " failed";
    if (ec != 0) {
      char buf[256];
      ERR_error_string_n(ec, buf, sizeof buf);
      detail += ": ";
      detail += buf;
    }
    e = make_err(ErrorCode::Io, detail);
    return -1;
  }
}

bool Conn::write_all(std::string_view data, Deadline& dl, const RequestOptions& o, Error& e) {
  size_t off = 0;
  while (off < data.size()) {
    if (ssl_ == nullptr) {
      const ssize_t n = ::send(fd_, data.data() + off, data.size() - off, MSG_NOSIGNAL);
      if (n > 0) {
        off += static_cast<size_t>(n);
        dl.touch();
        continue;
      }
      if (n < 0 && errno == EINTR) continue;
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        if (!wait(POLLOUT, dl, o, e)) return false;
        continue;
      }
      e = make_err(ErrorCode::Io, "send to " + host_ + " failed: " + sys_err(errno));
      return false;
    }
    const size_t chunk = std::min<size_t>(data.size() - off, static_cast<size_t>(INT_MAX));
    const int n = SSL_write(ssl_, data.data() + off, static_cast<int>(chunk));
    if (n > 0) {
      off += static_cast<size_t>(n);
      dl.touch();
      continue;
    }
    const int se = SSL_get_error(ssl_, n);
    if (se == SSL_ERROR_WANT_WRITE) {
      if (!wait(POLLOUT, dl, o, e)) return false;
      continue;
    }
    if (se == SSL_ERROR_WANT_READ) {
      if (!wait(POLLIN, dl, o, e)) return false;
      continue;
    }
    const unsigned long ec = ERR_get_error();
    std::string detail = "TLS write to " + host_ + " failed";
    if (ec != 0) {
      char buf[256];
      ERR_error_string_n(ec, buf, sizeof buf);
      detail += ": ";
      detail += buf;
    }
    e = make_err(ErrorCode::Io, detail);
    return false;
  }
  return true;
}

// Idle keep-alive connections, keyed by scheme://host:port. Each entry is
// owned by the pool between requests and checked out by one thread at a time.
struct IdleConnection {
  std::unique_ptr<Conn> conn;
  Clock::time_point since;
};

std::string connection_key(const Url& url) {
  std::string host = url.host;
  for (char& c : host) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return url.scheme + "://" + host + ":" + std::to_string(url.effective_port());
}

std::mutex& pool_mutex() {
  static std::mutex m;
  return m;
}

std::map<std::string, std::vector<IdleConnection>>& connection_pool() {
  static std::map<std::string, std::vector<IdleConnection>> pool;
  return pool;
}

void prune_pool_locked() {
  const auto now = Clock::now();
  auto& pool = connection_pool();
  for (auto it = pool.begin(); it != pool.end();) {
    auto& v = it->second;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const IdleConnection& c) {
              return now - c.since > std::chrono::seconds(10);
            }),
            v.end());
    if (v.empty()) it = pool.erase(it);
    else ++it;
  }
}

std::unique_ptr<Conn> acquire_connection(const Url& url, const RequestOptions& opts, Deadline& dl, Error& e,
                                         bool* reused = nullptr) {
  if (reused != nullptr) *reused = false;
  const std::string key = connection_key(url);
  {
    std::lock_guard<std::mutex> lock(pool_mutex());
    prune_pool_locked();
    auto it = connection_pool().find(key);
    if (it != connection_pool().end()) {
      auto& idle = it->second;
      while (!idle.empty()) {
        std::unique_ptr<Conn> c = std::move(idle.back().conn);
        idle.pop_back();
        if (c != nullptr && c->healthy_idle()) {
          if (reused != nullptr) *reused = true;
          return c;
        }
      }
      if (idle.empty()) connection_pool().erase(it);
    }
  }
  auto c = std::make_unique<Conn>();
  e = c->open(url, opts, dl);
  if (!e.ok()) return nullptr;
  return c;
}

void release_connection(std::unique_ptr<Conn> conn, const Url& url) {
  if (conn == nullptr || !conn->healthy_idle()) return;
  const std::string key = connection_key(url);
  std::lock_guard<std::mutex> lock(pool_mutex());
  prune_pool_locked();
  auto& pool = connection_pool();
  size_t total = 0;
  for (const auto& kv : pool) total += kv.second.size();
  if (total >= 64) return;
  auto& idle = pool[key];
  // Keep enough idle connections for the page's parallel image/CSS workers
  // so bursts of subresources reuse their TLS sessions instead of repeating
  // a handshake for every few images.
  if (idle.size() >= 16) idle.erase(idle.begin());
  idle.push_back(IdleConnection{std::move(conn), Clock::now()});
}

// Buffered reader over a Conn.
class Reader {
 public:
  enum class LineStatus { Ok, Eof, TooLong, Error };

  Reader(Conn& conn, Deadline& dl, const RequestOptions& o) : conn_(conn), dl_(dl), opts_(o) {}

  LineStatus read_line(std::string& line, size_t max_len, Error& e) {
    for (;;) {
      const size_t nl = buf_.find('\n', pos_);
      if (nl != std::string::npos) {
        if (nl - pos_ > max_len) return too_long(max_len, e);
        line.assign(buf_, pos_, nl - pos_);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        pos_ = nl + 1;
        return LineStatus::Ok;
      }
      if (buf_.size() - pos_ > max_len + 1) return too_long(max_len, e);
      if (eof_) return LineStatus::Eof;
      const long r = fill(e);
      if (r < 0) return LineStatus::Error;
      if (r == 0) eof_ = true;
    }
  }

  // Reads exactly n bytes into out, appending them. Fails with ConnectionClosed
  // when the peer closes early.
  bool read_exact(size_t n, std::string& out, Error& e) {
    while (n > 0) {
      if (pos_ < buf_.size()) {
        const size_t take = std::min(n, buf_.size() - pos_);
        out.append(buf_, pos_, take);
        pos_ += take;
        n -= take;
        continue;
      }
      const long r = fill(e);
      if (r < 0) return false;
      if (r == 0) {
        e = make_err(ErrorCode::ConnectionClosed, "connection closed before the response body was complete");
        return false;
      }
    }
    return true;
  }

  bool has_buffered() const { return pos_ < buf_.size(); }
  bool received_any() const { return received_any_; }

  // Reads until EOF, enforcing the cap.
  bool read_to_eof(std::string& out, size_t cap, Error& e) {
    for (;;) {
      const size_t avail = buf_.size() - pos_;
      if (avail > 0) {
        if (out.size() + avail > cap) return body_too_large(cap, e);
        out.append(buf_, pos_, avail);
        pos_ = buf_.size();
      }
      const long r = fill(e);
      if (r < 0) return false;
      if (r == 0) return true;
    }
  }

 private:
  LineStatus too_long(size_t max_len, Error& e) {
    e = make_err(ErrorCode::TooLarge, "HTTP line exceeds " + std::to_string(max_len) + " bytes");
    return LineStatus::TooLong;
  }
  static bool body_too_large(size_t cap, Error& e) {
    e = make_err(ErrorCode::TooLarge, "response body exceeds " + std::to_string(cap) + " bytes");
    return false;
  }

  // 1+ bytes appended, 0 at EOF, -1 on error.
  long fill(Error& e) {
    if (pos_ == buf_.size()) {
      buf_.clear();
      pos_ = 0;
    } else if (pos_ > 65536) {
      buf_.erase(0, pos_);
      pos_ = 0;
    }
    const long n = conn_.read_some(tmp_, sizeof tmp_, dl_, opts_, e);
    if (n > 0) {
      received_any_ = true;
      buf_.append(tmp_, static_cast<size_t>(n));
    }
    return n;
  }

  Conn& conn_;
  Deadline& dl_;
  const RequestOptions& opts_;
  std::string buf_;
  size_t pos_ = 0;
  bool eof_ = false;
  bool received_any_ = false;
  char tmp_[16384];
};

bool is_tchar(unsigned char c) {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return true;
  switch (c) {
    case '!': case '#': case '$': case '%': case '&': case '\'': case '*': case '+':
    case '-': case '.': case '^': case '_': case '`': case '|': case '~':
      return true;
    default:
      return false;
  }
}

int hex_digit_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

struct Head {
  std::string version;
  int status = 0;
  std::string reason;
  std::vector<std::pair<std::string, std::string>> headers;
};

bool read_head(Reader& r, const RequestOptions& o, Head& h, Error& e) {
  h = Head{};
  std::string line;
  size_t total = 0;
  for (;;) {
    const Reader::LineStatus st = r.read_line(line, 16 * 1024, e);
    if (st == Reader::LineStatus::Eof) {
      e = make_err(ErrorCode::ConnectionClosed, "server closed the connection without sending a response");
      return false;
    }
    if (st != Reader::LineStatus::Ok) return false;
    total += line.size() + 2;
    if (total > o.max_header_bytes) {
      e = make_err(ErrorCode::TooLarge, "response headers exceed " + std::to_string(o.max_header_bytes) + " bytes");
      return false;
    }
    if (line.rfind("HTTP/", 0) != 0) {
      e = make_err(ErrorCode::Protocol, "malformed HTTP status line");
      return false;
    }
    const size_t sp1 = line.find(' ', 5);
    if (sp1 == std::string::npos) {
      e = make_err(ErrorCode::Protocol, "malformed HTTP status line");
      return false;
    }
    h.version = line.substr(5, sp1 - 5);
    if (h.version != "1.1" && h.version != "1.0") {
      e = make_err(ErrorCode::Protocol, "unsupported HTTP version '" + h.version + "'");
      return false;
    }
    size_t i = sp1 + 1;
    while (i < line.size() && line[i] == ' ') ++i;
    if (i + 3 > line.size()) {
      e = make_err(ErrorCode::Protocol, "malformed HTTP status line");
      return false;
    }
    int status = 0;
    for (int k = 0; k < 3; ++k) {
      const char c = line[i + static_cast<size_t>(k)];
      if (c < '0' || c > '9') {
        e = make_err(ErrorCode::Protocol, "malformed HTTP status code");
        return false;
      }
      status = status * 10 + (c - '0');
    }
    if (status < 100) {
      e = make_err(ErrorCode::Protocol, "malformed HTTP status code");
      return false;
    }
    i += 3;
    h.status = status;
    if (i < line.size()) {
      if (line[i] != ' ') {
        e = make_err(ErrorCode::Protocol, "malformed HTTP status line");
        return false;
      }
      h.reason = line.substr(i + 1);
    }
    break;
  }

  for (;;) {
    const Reader::LineStatus st = r.read_line(line, 32 * 1024, e);
    if (st == Reader::LineStatus::Eof) {
      e = make_err(ErrorCode::ConnectionClosed, "connection closed while reading the response headers");
      return false;
    }
    if (st != Reader::LineStatus::Ok) return false;
    total += line.size() + 2;
    if (total > o.max_header_bytes) {
      e = make_err(ErrorCode::TooLarge, "response headers exceed " + std::to_string(o.max_header_bytes) + " bytes");
      return false;
    }
    if (line.empty()) break;
    if (line[0] == ' ' || line[0] == '\t') {
      e = make_err(ErrorCode::Protocol, "obsolete folded HTTP header");
      return false;
    }
    const size_t colon = line.find(':');
    if (colon == std::string::npos || colon == 0) {
      e = make_err(ErrorCode::Protocol, "malformed HTTP header line");
      return false;
    }
    std::string name = line.substr(0, colon);
    for (const char ch : name) {
      if (!is_tchar(static_cast<unsigned char>(ch))) {
        e = make_err(ErrorCode::Protocol, "invalid character in an HTTP header name");
        return false;
      }
    }
    std::string value = trim_ows(std::string_view(line).substr(colon + 1));
    for (const char ch : value) {
      const unsigned char c = static_cast<unsigned char>(ch);
      if ((c < 0x20 && c != '\t') || c == 0x7F) {
        e = make_err(ErrorCode::Protocol, "control character in an HTTP header value");
        return false;
      }
    }
    h.headers.emplace_back(lower_ascii(std::move(name)), std::move(value));
    if (h.headers.size() > 512) {
      e = make_err(ErrorCode::TooLarge, "too many response headers");
      return false;
    }
  }
  return true;
}

bool is_redirect_status(int s) { return s == 301 || s == 302 || s == 303 || s == 307 || s == 308; }

using HeaderList = std::vector<std::pair<std::string, std::string>>;

bool parse_content_length(const HeaderList& headers, bool& present, uint64_t& value, Error& e) {
  present = false;
  value = 0;
  for (const auto& kv : headers) {
    if (kv.first != "content-length") continue;
    // A header may hold a comma-separated list; all values must agree.
    size_t start = 0;
    for (;;) {
      const size_t comma = kv.second.find(',', start);
      const std::string part = trim_ows(std::string_view(kv.second).substr(start, comma == std::string::npos ? std::string::npos : comma - start));
      if (part.empty()) {
        e = make_err(ErrorCode::Protocol, "invalid Content-Length header");
        return false;
      }
      uint64_t v = 0;
      for (const char c : part) {
        if (c < '0' || c > '9' || v > (UINT64_MAX - 9) / 10) {
          e = make_err(ErrorCode::Protocol, "invalid Content-Length header");
          return false;
        }
        v = v * 10 + static_cast<uint64_t>(c - '0');
      }
      if (present && v != value) {
        e = make_err(ErrorCode::Protocol, "conflicting Content-Length headers");
        return false;
      }
      present = true;
      value = v;
      if (comma == std::string::npos) break;
      start = comma + 1;
    }
  }
  return true;
}

struct TransferEncoding {
  bool present = false;
  bool chunked = false;       // final coding is chunked
  bool other_coding = false;  // a coding besides chunked/identity that we cannot undo
};

bool parse_transfer_encoding(const HeaderList& headers, TransferEncoding& te, Error& e) {
  std::vector<std::string> codings;
  for (const auto& kv : headers) {
    if (kv.first != "transfer-encoding") continue;
    te.present = true;
    size_t start = 0;
    for (;;) {
      const size_t comma = kv.second.find(',', start);
      const std::string part = lower_ascii(trim_ows(std::string_view(kv.second).substr(start, comma == std::string::npos ? std::string::npos : comma - start)));
      if (!part.empty()) codings.push_back(part);
      if (comma == std::string::npos) break;
      start = comma + 1;
    }
  }
  if (codings.empty()) {
    if (te.present) {
      e = make_err(ErrorCode::Protocol, "invalid Transfer-Encoding header");
      return false;
    }
    return true;
  }
  te.chunked = codings.back() == "chunked";
  for (size_t i = 0; i + 1 < codings.size(); ++i) {
    if (codings[i] == "chunked") {
      e = make_err(ErrorCode::Protocol, "chunked must be the final transfer coding");
      return false;
    }
  }
  for (size_t i = 0; i + 1 < codings.size(); ++i) {
    if (codings[i] != "identity") te.other_coding = true;
  }
  if (!te.chunked && codings.back() != "identity") te.other_coding = true;
  return true;
}

bool read_chunked(Reader& r, std::string& out, size_t cap, Error& e) {
  for (;;) {
    std::string line;
    Reader::LineStatus st = r.read_line(line, 4096, e);
    if (st == Reader::LineStatus::Eof) {
      e = make_err(ErrorCode::ConnectionClosed, "connection closed before the last chunk");
      return false;
    }
    if (st != Reader::LineStatus::Ok) return false;
    const size_t semi = line.find(';');
    if (semi != std::string::npos) line.resize(semi);
    line = trim_ows(line);
    if (line.empty()) {
      e = make_err(ErrorCode::Protocol, "missing chunk size");
      return false;
    }
    uint64_t size = 0;
    int digits = 0;
    for (const char c : line) {
      const int hv = hex_digit_value(c);
      if (hv < 0 || ++digits > 16) {
        e = make_err(ErrorCode::Protocol, "invalid chunk size");
        return false;
      }
      size = size * 16 + static_cast<uint64_t>(hv);
    }
    if (size == 0) {
      // Trailer section: header lines up to an empty line.
      for (;;) {
        st = r.read_line(line, 8192, e);
        if (st == Reader::LineStatus::Eof) {
          e = make_err(ErrorCode::ConnectionClosed, "connection closed inside the chunk trailers");
          return false;
        }
        if (st != Reader::LineStatus::Ok) return false;
        if (line.empty()) return true;
      }
    }
    if (out.size() + size > cap) {
      e = make_err(ErrorCode::TooLarge, "response body exceeds " + std::to_string(cap) + " bytes");
      return false;
    }
    if (!r.read_exact(static_cast<size_t>(size), out, e)) return false;
    // Each chunk's data is followed by CRLF.
    std::string crlf;
    st = r.read_line(crlf, 16, e);
    if (st == Reader::LineStatus::Eof) {
      e = make_err(ErrorCode::ConnectionClosed, "connection closed inside a chunk");
      return false;
    }
    if (st != Reader::LineStatus::Ok) return false;
    if (!crlf.empty()) {
      e = make_err(ErrorCode::Protocol, "missing CRLF after chunk data");
      return false;
    }
  }
}

// Inflates one stream. window_bits: 15+16 = gzip only, 15 = zlib, -15 = raw deflate.
bool inflate_stream(std::string_view in, int window_bits, size_t cap, std::string& out, Error& e) {
  z_stream zs{};
  if (inflateInit2(&zs, window_bits) != Z_OK) {
    e = make_err(ErrorCode::Decompress, "could not start decompression");
    return false;
  }
  size_t in_pos = 0;  // bytes of `in` handed to zlib so far
  auto feed = [&]() {
    if (zs.avail_in == 0 && in_pos < in.size()) {
      const size_t chunk = std::min<size_t>(in.size() - in_pos, static_cast<size_t>(UINT_MAX));
      zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.data() + in_pos));
      zs.avail_in = static_cast<uInt>(chunk);
      in_pos += chunk;
    }
  };

  unsigned char buf[32768];
  for (;;) {
    feed();
    zs.next_out = buf;
    zs.avail_out = sizeof buf;
    const int ret = inflate(&zs, Z_NO_FLUSH);
    const size_t produced = sizeof buf - zs.avail_out;
    if (produced > 0) {
      if (out.size() + produced > cap) {
        inflateEnd(&zs);
        e = make_err(ErrorCode::TooLarge, "decoded response body exceeds " + std::to_string(cap) + " bytes");
        return false;
      }
      out.append(reinterpret_cast<const char*>(buf), produced);
    }
    if (ret == Z_STREAM_END) {
      // Concatenated gzip members: if more input follows, reset and continue.
      if (window_bits == 15 + 16) {
        const size_t rest_off = in_pos - zs.avail_in;
        size_t rest = in.size() - rest_off;
        // Trailing zero padding is sometimes appended by encoders.
        bool only_zeros = true;
        for (size_t k = rest_off; k < in.size(); ++k) {
          if (in[k] != 0) {
            only_zeros = false;
            break;
          }
        }
        if (rest > 0 && !only_zeros) {
          if (inflateReset(&zs) != Z_OK) {
            inflateEnd(&zs);
            e = make_err(ErrorCode::Decompress, "could not reset gzip decompression");
            return false;
          }
          zs.avail_in = 0;
          zs.next_in = nullptr;
          in_pos = rest_off;
          continue;
        }
      }
      inflateEnd(&zs);
      return true;
    }
    if (ret == Z_OK) continue;
    if (ret == Z_BUF_ERROR) {
      const size_t rest_off = in_pos - zs.avail_in;
      const bool no_more_input = rest_off >= in.size();
      if (no_more_input) {
        inflateEnd(&zs);
        e = make_err(ErrorCode::Decompress, "compressed data is truncated");
        return false;
      }
      continue;
    }
    const std::string detail = zs.msg != nullptr ? std::string(zs.msg) : std::string("corrupt data");
    inflateEnd(&zs);
    e = make_err(ErrorCode::Decompress, "compressed data is corrupt: " + detail);
    return false;
  }
}

bool gunzip(std::string_view in, size_t cap, std::string& out, Error& e) {
  return inflate_stream(in, 15 + 16, cap, out, e);
}

bool inflate_deflate(std::string_view in, size_t cap, std::string& out, Error& e) {
  Error first;
  if (inflate_stream(in, 15, cap, out, first)) return true;
  // Fall back to raw deflate (some servers omit the zlib wrapper).
  Error second;
  if (inflate_stream(in, -15, cap, out, second)) return true;
  e = std::move(first);
  if (e.code == ErrorCode::TooLarge) return false;
  e = std::move(second);
  return false;
}

// Decodes the Content-Encoding chain (applied in reverse order).
bool decode_content(std::string_view encoded, const Head& h, size_t cap, std::string& out, Error& e) {
  std::vector<std::string> codings;
  for (const auto& kv : h.headers) {
    if (kv.first != "content-encoding") continue;
    size_t start = 0;
    for (;;) {
      const size_t comma = kv.second.find(',', start);
      const std::string part = lower_ascii(trim_ows(std::string_view(kv.second).substr(start, comma == std::string::npos ? std::string::npos : comma - start)));
      if (!part.empty()) codings.push_back(part);
      if (comma == std::string::npos) break;
      start = comma + 1;
    }
  }
  std::string cur(encoded);
  for (auto it = codings.rbegin(); it != codings.rend(); ++it) {
    const std::string& coding = *it;
    if (coding == "identity" || coding == "none") continue;
    std::string decoded;
    bool ok = false;
    if (coding == "gzip" || coding == "x-gzip") {
      ok = gunzip(cur, cap, decoded, e);
    } else if (coding == "deflate") {
      ok = inflate_deflate(cur, cap, decoded, e);
    } else {
      e = make_err(ErrorCode::UnsupportedEncoding, "unsupported content encoding '" + coding + "'");
      return false;
    }
    if (!ok) return false;
    cur = std::move(decoded);
  }
  out = std::move(cur);
  return true;
}

// ---------------------------------------------------------------- cookies
// A small browser-style cookie jar shared by document, subresource and script
// requests. It implements the practical subset real sites use: host/domain and
// path matching, Secure, Max-Age/Expires, replacement and deletion. SameSite
// and public-suffix policies are not enforced.
struct StoredCookie {
  std::string name;
  std::string value;
  std::string domain;
  std::string path;
  bool host_only = false;
  bool secure = false;
  bool persistent = false;
  int64_t expires_unix = 0;
};

std::mutex& cookie_mutex() {
  static std::mutex m;
  return m;
}

std::vector<StoredCookie>& cookie_store() {
  static std::vector<StoredCookie> store;
  return store;
}

int64_t days_from_civil(int y, unsigned m, unsigned d) {
  y -= m <= 2 ? 1 : 0;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153u * (m > 2 ? m - 3 : m + 9) + 2u) / 5u + d - 1u;
  const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool is_cookie_date_delim(char c) {
  const unsigned char u = static_cast<unsigned char>(c);
  return u == 0x09 || (u >= 0x20 && u <= 0x2F) || (u >= 0x3B && u <= 0x40) ||
         (u >= 0x5B && u <= 0x60) || (u >= 0x7B && u <= 0x7E);
}

bool parse_cookie_expires(std::string_view raw, int64_t& out) {
  int day = 0, year = 0, hour = 0, minute = 0, second = 0, month = 0;
  bool have_day = false, have_year = false, have_time = false, have_month = false;
  size_t i = 0;
  while (i < raw.size()) {
    while (i < raw.size() && is_cookie_date_delim(raw[i])) ++i;
    const size_t start = i;
    while (i < raw.size() && !is_cookie_date_delim(raw[i])) ++i;
    if (start == i) continue;
    const std::string_view tok = raw.substr(start, i - start);
    if (tok.find(':') != std::string_view::npos) {
      if (have_time) continue;
      int vals[3] = {0, 0, 0};
      int vi = 0;
      int digits = 0;
      bool ok = true;
      for (const char c : tok) {
        if (c == ':') {
          if (digits == 0 || vi >= 2) { ok = false; break; }
          ++vi;
          digits = 0;
        } else if (c >= '0' && c <= '9') {
          if (digits >= 2) { ok = false; break; }
          vals[vi] = vals[vi] * 10 + (c - '0');
          ++digits;
        } else {
          ok = false;
          break;
        }
      }
      if (ok && vi == 2 && digits > 0) {
        hour = vals[0];
        minute = vals[1];
        second = vals[2];
        have_time = true;
      }
      continue;
    }
    bool digits = !tok.empty() && tok.size() <= 4;
    int val = 0;
    for (const char c : tok) {
      if (c < '0' || c > '9') { digits = false; break; }
      val = val * 10 + (c - '0');
    }
    if (digits) {
      if (!have_day && tok.size() <= 2) {
        day = val;
        have_day = true;
        continue;
      }
      if (!have_year && tok.size() >= 2) {
        year = tok.size() == 2 ? (val >= 70 ? 1900 + val : 2000 + val) : val;
        have_year = true;
      }
      continue;
    }
    if (!have_month) {
      static constexpr const char* kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                              "jul", "aug", "sep", "oct", "nov", "dec"};
      const std::string prefix = lower_ascii(tok.substr(0, std::min<size_t>(3, tok.size())));
      for (int mi = 0; mi < 12; ++mi) {
        if (prefix == kMonths[mi]) {
          month = mi + 1;
          have_month = true;
          break;
        }
      }
    }
  }
  if (!have_day || !have_year || !have_month || !have_time) return false;
  if (year < 1601 || day < 1 || day > 31 || month < 1 || month > 12 || hour < 0 || hour > 23 ||
      minute < 0 || minute > 59 || second < 0 || second > 60) {
    return false;
  }
  out = days_from_civil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400 +
        static_cast<int64_t>(hour) * 3600 + static_cast<int64_t>(minute) * 60 + second;
  return true;
}

bool parse_cookie_int(std::string_view raw, int64_t& out) {
  const std::string s = trim_ows(raw);
  if (s.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (s[i] == '-') { neg = true; ++i; }
  else if (s[i] == '+') { ++i; }
  if (i >= s.size()) return false;
  uint64_t v = 0;
  for (; i < s.size(); ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    const uint64_t d = static_cast<uint64_t>(s[i] - '0');
    if (v > (UINT64_MAX - d) / 10u) return false;
    v = v * 10u + d;
  }
  if (neg) {
    if (v > static_cast<uint64_t>(INT64_MAX) + 1u) return false;
    out = v == static_cast<uint64_t>(INT64_MAX) + 1u ? INT64_MIN : -static_cast<int64_t>(v);
  } else {
    if (v > static_cast<uint64_t>(INT64_MAX)) return false;
    out = static_cast<int64_t>(v);
  }
  return true;
}

std::string cookie_default_path(std::string_view path) {
  if (path.empty() || path[0] != '/') return "/";
  const size_t slash = path.rfind('/');
  if (slash == std::string_view::npos || slash == 0) return "/";
  return std::string(path.substr(0, slash));
}

bool cookie_domain_matches(std::string_view host, const StoredCookie& c) {
  if (host == c.domain) return true;
  if (c.host_only || host.size() <= c.domain.size()) return false;
  const size_t off = host.size() - c.domain.size();
  return host[off - 1] == '.' && host.substr(off) == c.domain;
}

bool cookie_path_matches(std::string_view request_path, std::string_view cookie_path) {
  if (request_path.empty()) request_path = "/";
  if (request_path == cookie_path) return true;
  if (request_path.size() <= cookie_path.size() || request_path.substr(0, cookie_path.size()) != cookie_path) return false;
  return cookie_path.back() == '/' || request_path[cookie_path.size()] == '/';
}

void store_set_cookie(std::string_view raw, const Url& req) {
  const std::string s = trim_ows(raw);
  const size_t semi = s.find(';');
  const std::string pair = semi == std::string::npos ? s : s.substr(0, semi);
  const size_t eq = pair.find('=');
  if (eq == std::string::npos || eq == 0) return;
  StoredCookie c;
  c.name = trim_ows(pair.substr(0, eq));
  c.value = trim_ows(pair.substr(eq + 1));
  if (c.name.empty()) return;
  c.domain = lower_ascii(req.host);
  c.path = cookie_default_path(req.path);
  c.host_only = true;
  bool domain_attr = false;
  bool expired = false;
  bool have_max_age = false;
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  size_t pos = semi == std::string::npos ? s.size() : semi + 1;
  while (pos < s.size()) {
    const size_t next = s.find(';', pos);
    const std::string attr = trim_ows(next == std::string::npos ? std::string_view(s).substr(pos)
                                                                : std::string_view(s).substr(pos, next - pos));
    if (!attr.empty()) {
      const size_t aeq = attr.find('=');
      const std::string aname = lower_ascii(trim_ows(aeq == std::string::npos ? attr : attr.substr(0, aeq)));
      const std::string aval = aeq == std::string::npos ? std::string() : trim_ows(attr.substr(aeq + 1));
      if (aname == "domain") {
        std::string dom = lower_ascii(aval);
        while (!dom.empty() && dom.front() == '.') dom.erase(dom.begin());
        if (dom.empty()) return;
        StoredCookie check;
        check.domain = dom;
        check.host_only = false;
        if (!cookie_domain_matches(c.domain, check)) return;
        c.domain = dom;
        c.host_only = false;
        domain_attr = true;
      } else if (aname == "path") {
        if (!aval.empty() && aval[0] == '/') c.path = aval;
      } else if (aname == "secure") {
        c.secure = true;
      } else if (aname == "max-age") {
        int64_t secs = 0;
        if (parse_cookie_int(aval, secs)) {
          have_max_age = true;
          if (secs <= 0) {
            expired = true;
          } else {
            c.persistent = true;
            c.expires_unix = now + secs;
          }
        }
      } else if (aname == "expires") {
        if (!have_max_age && !c.persistent) {
          int64_t when = 0;
          if (parse_cookie_expires(aval, when)) {
            c.persistent = true;
            c.expires_unix = when;
            if (when <= now) expired = true;
          }
        }
      }
    }
    if (next == std::string::npos) break;
    pos = next + 1;
  }
  (void)domain_attr;
  std::lock_guard<std::mutex> lock(cookie_mutex());
  auto& store = cookie_store();
  store.erase(std::remove_if(store.begin(), store.end(), [&](const StoredCookie& e) {
                return e.name == c.name && e.domain == c.domain && e.path == c.path;
              }),
              store.end());
  if (expired) return;
  if (store.size() >= 300u) store.erase(store.begin());
  store.push_back(std::move(c));
}

void store_response_cookies(const std::vector<std::pair<std::string, std::string>>& headers, const Url& req) {
  for (const auto& kv : headers) {
    if (kv.first == "set-cookie") store_set_cookie(kv.second, req);
  }
}

std::string cookie_header_for(const Url& req) {
  if (!req.is_http() || req.host.empty()) return std::string();
  const std::string host = lower_ascii(req.host);
  const bool https = req.scheme == "https";
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  std::vector<const StoredCookie*> chosen;
  std::lock_guard<std::mutex> lock(cookie_mutex());
  auto& store = cookie_store();
  store.erase(std::remove_if(store.begin(), store.end(), [&](const StoredCookie& c) {
                return c.persistent && c.expires_unix <= now;
              }),
              store.end());
  for (const StoredCookie& c : store) {
    if (!cookie_domain_matches(host, c)) continue;
    if (c.secure && !https) continue;
    if (!cookie_path_matches(req.path, c.path)) continue;
    chosen.push_back(&c);
  }
  std::sort(chosen.begin(), chosen.end(), [](const StoredCookie* a, const StoredCookie* b) {
    return a->path.size() > b->path.size();
  });
  std::string out;
  for (const StoredCookie* c : chosen) {
    const size_t need = c->name.size() + c->value.size() + 2 + (out.empty() ? 0 : 2);
    if (out.size() + need > 8192) break;
    if (!out.empty()) out += "; ";
    out += c->name;
    out += '=';
    out += c->value;
  }
  return out;
}

}  // namespace

std::string cookie_header_for_url(const Url& req) { return cookie_header_for(req); }

void store_cookie_string(std::string_view raw, const Url& req) { store_set_cookie(raw, req); }

void clear_cookie_jar() {
  std::lock_guard<std::mutex> lock(cookie_mutex());
  cookie_store().clear();
}

// ---------------------------------------------------------------- Response

const std::string* Response::header(std::string_view name) const {
  const std::string key = lower_ascii(std::string(name));
  for (const auto& kv : headers) {
    if (kv.first == key) return &kv.second;
  }
  return nullptr;
}

std::string Response::header_or(std::string_view name, std::string_view fallback) const {
  const std::string* v = header(name);
  return v != nullptr ? *v : std::string(fallback);
}

// ---------------------------------------------------------------- HttpClient

Result<Response> HttpClient::get(std::string_view url, const RequestOptions& opts) {
  std::string perr;
  const auto parsed = parse_url(url, nullptr, &perr);
  if (!parsed) return make_err(ErrorCode::BadUrl, perr.empty() ? "invalid URL" : perr);
  return fetch(*parsed, opts);
}

Result<Response> HttpClient::post(std::string_view url, std::string body, std::string_view content_type, RequestOptions opts) {
  opts.method = "POST";
  opts.body = std::move(body);
  opts.has_body = true;
  opts.content_type = std::string(content_type);
  return get(url, opts);
}

Result<Response> HttpClient::fetch(const Url& start, const RequestOptions& opts) {
  Url cur = start;
  cur.fragment.clear();
  cur.has_fragment = false;

  Deadline dl;
  dl.total_ms = opts.total_timeout_ms;
  dl.idle_ms = opts.idle_timeout_ms;
  std::vector<std::pair<int, std::string>> redirects;

  auto eq_ci = [](std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
      char x = a[i];
      char y = b[i];
      if (x >= 'a' && x <= 'z') x = static_cast<char>(x - 'a' + 'A');
      if (y >= 'a' && y <= 'z') y = static_cast<char>(y - 'a' + 'A');
      if (x != y) return false;
    }
    return true;
  };
  const auto carries_body = [&opts](std::string_view m) {
    if (m == "GET" || m == "HEAD") return false;
    if (m == "OPTIONS" || m == "DELETE") return opts.has_body || !opts.body.empty();
    return true;
  };
  std::string method = opts.method.empty() ? std::string("GET") : opts.method;
  bool send_body = carries_body(method);
  std::string post_body = opts.body;
  std::string post_type = opts.content_type.empty() ? std::string("application/x-www-form-urlencoded") : opts.content_type;
  std::vector<std::pair<std::string, std::string>> custom_headers;
  for (const auto& kv : opts.headers) {
    if (kv.first.empty()) continue;
    if (kv.first.find('\r') != std::string::npos || kv.first.find('\n') != std::string::npos) continue;
    if (kv.second.find('\r') != std::string::npos || kv.second.find('\n') != std::string::npos) continue;
    custom_headers.push_back(kv);
  }

  for (int hop = 0;; ++hop) {
    if (cur.scheme != "http" && cur.scheme != "https") {
      if (redirects.empty()) {
        return make_err(ErrorCode::UnsupportedScheme, "unsupported URL scheme '" + cur.scheme + "' (only http and https can be fetched)");
      }
      return make_err(ErrorCode::UnsupportedScheme, "redirect to unsupported scheme '" + cur.scheme + "'");
    }
    if (cur.host.empty()) return make_err(ErrorCode::BadUrl, "URL has no host name");

    // Request.
    const auto find_header = [&custom_headers, &eq_ci](std::string_view name) -> const std::string* {
      for (const auto& kv : custom_headers) {
        if (eq_ci(kv.first, name)) return &kv.second;
      }
      return nullptr;
    };
    const std::string jar_cookie =
        opts.use_cookies && find_header("cookie") == nullptr ? cookie_header_for(cur) : std::string();
    std::string req;
    req.reserve(256 + cur.path_query().size() + (send_body ? post_body.size() : 0));
    req += method;
    req += " ";
    req += cur.path_query();
    req += " HTTP/1.1\r\n";
    req += "Host: " + cur.host_header() + "\r\n";
    const std::string* custom_ua = find_header("user-agent");
    req += "User-Agent: " + (custom_ua != nullptr ? *custom_ua : opts.user_agent) + "\r\n";
    const std::string* custom_accept = find_header("accept");
    req += "Accept: " + (custom_accept != nullptr ? *custom_accept
                                                 : std::string("text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8")) + "\r\n";
    const std::string* custom_lang = find_header("accept-language");
    const std::string& accept_lang = custom_lang != nullptr ? *custom_lang : opts.accept_language;
    if (!accept_lang.empty()) req += "Accept-Language: " + accept_lang + "\r\n";
    req += "Accept-Encoding: gzip, deflate\r\n";
    if (!jar_cookie.empty()) req += "Cookie: " + jar_cookie + "\r\n";
    for (const auto& kv : custom_headers) {
      if (eq_ci(kv.first, "host") || eq_ci(kv.first, "content-length") || eq_ci(kv.first, "connection") ||
          eq_ci(kv.first, "transfer-encoding") || eq_ci(kv.first, "content-type") || eq_ci(kv.first, "accept") ||
          eq_ci(kv.first, "user-agent") || eq_ci(kv.first, "accept-encoding") ||
          eq_ci(kv.first, "accept-language")) {
        continue;
      }
      req += kv.first + ": " + kv.second + "\r\n";
    }
    if (send_body) {
      const std::string* custom_type = find_header("content-type");
      req += "Content-Type: " + (custom_type != nullptr && !custom_type->empty() ? *custom_type : post_type) + "\r\n";
      req += "Content-Length: " + std::to_string(post_body.size()) + "\r\n";
    }
    req += "Connection: keep-alive\r\n";
    req += "\r\n";
    if (send_body) req += post_body;

    Error e;
    Head head;
    std::unique_ptr<Conn> conn;
    std::unique_ptr<Reader> reader;
    bool retried_stale = false;
    const auto retryable_stale_error = [](const Error& err) {
      return err.code == ErrorCode::ConnectionClosed || err.code == ErrorCode::Io;
    };
    for (;;) {
      bool reused = false;
      conn = acquire_connection(cur, opts, dl, e, &reused);
      if (conn == nullptr) return e;
      if (!conn->write_all(req, dl, opts, e)) {
        if (reused && !retried_stale && !send_body && retryable_stale_error(e)) {
          retried_stale = true;
          conn.reset();
          continue;
        }
        return e;
      }
      reader = std::make_unique<Reader>(*conn, dl, opts);
      // Response head, skipping interim 1xx responses.
      Head attempt_head;
      bool head_ok = false;
      for (int interim = 0;; ++interim) {
        if (!read_head(*reader, opts, attempt_head, e)) break;
        if (attempt_head.status == 101) return make_err(ErrorCode::Protocol, "unexpected 101 Switching Protocols");
        if (attempt_head.status >= 200) {
          head_ok = true;
          break;
        }
        if (interim >= 8) {
          e = make_err(ErrorCode::Protocol, "too many interim 1xx responses");
          break;
        }
      }
      if (head_ok) {
        head = std::move(attempt_head);
        break;
      }
      if (reused && !retried_stale && !send_body && !reader->received_any() && retryable_stale_error(e)) {
        // The server closed this idle keep-alive socket just as we reused it.
        // Retry once on a fresh connection without any response bytes seen.
        retried_stale = true;
        reader.reset();
        conn.reset();
        continue;
      }
      return e;
    }
    if (opts.use_cookies) store_response_cookies(head.headers, cur);

    // Redirects: follow before reading the body.
    if (opts.follow_redirects && is_redirect_status(head.status)) {
      const std::string* loc = nullptr;
      for (const auto& kv : head.headers) {
        if (kv.first == "location") {
          loc = &kv.second;
          break;
        }
      }
      if (loc != nullptr && !loc->empty()) {
        if (static_cast<int>(redirects.size()) >= opts.max_redirects) {
          return make_err(ErrorCode::TooManyRedirects, "too many redirects (limit is " + std::to_string(opts.max_redirects) + ")");
        }
        std::string lerr;
        const auto target = parse_url(*loc, &cur, &lerr);
        if (!target) return make_err(ErrorCode::BadUrl, "invalid redirect location '" + *loc + "': " + lerr);
        redirects.emplace_back(head.status, target->serialize());
        const bool cross_host = !eq_ci(cur.scheme, target->scheme) || !eq_ci(cur.host, target->host) ||
                                cur.effective_port() != target->effective_port();
        cur = *target;
        cur.fragment.clear();
        cur.has_fragment = false;
        // 303 switches to GET; 301/302 do the same for POST; 307/308 keep
        // the method and resend the body.
        if (method != "GET" && method != "HEAD" &&
            (head.status == 303 || ((head.status == 301 || head.status == 302) && eq_ci(method, "POST")))) {
          method = "GET";
          post_body.clear();
          send_body = false;
        }
        if (cross_host) {
          custom_headers.erase(std::remove_if(custom_headers.begin(), custom_headers.end(),
                                               [&eq_ci](const std::pair<std::string, std::string>& kv) {
                                                 return eq_ci(kv.first, "authorization") || eq_ci(kv.first, "cookie");
                                               }),
                               custom_headers.end());
        }
        continue;
      }
    }

    Response resp;
    resp.status = head.status;
    resp.reason = std::move(head.reason);
    resp.http_version = std::move(head.version);
    resp.headers = std::move(head.headers);
    resp.url = cur;

    // Responses to HEAD never carry a body, even when Content-Length or
    // Transfer-Encoding is present; the same is true for null-body statuses.
    const bool bodyless = eq_ci(method, "HEAD") || (head.status >= 100 && head.status < 200) ||
                          head.status == 204 || head.status == 205 || head.status == 304;
    bool self_delimited = bodyless;
    if (!bodyless) {
      TransferEncoding te;
      if (!parse_transfer_encoding(resp.headers, te, e)) return e;
      bool has_cl = false;
      uint64_t cl = 0;
      if (!parse_content_length(resp.headers, has_cl, cl, e)) return e;
      if (te.present && te.chunked) {
        if (!read_chunked(*reader, resp.body, opts.max_body_bytes, e)) return e;
        self_delimited = true;
      } else if (te.present) {
        if (te.other_coding) {
          return make_err(ErrorCode::UnsupportedEncoding, "unsupported transfer encoding");
        }
        // Transfer-Encoding without chunked: body runs until the connection closes.
        if (!reader->read_to_eof(resp.body, opts.max_body_bytes, e)) return e;
      } else if (has_cl) {
        if (cl > opts.max_body_bytes) {
          return make_err(ErrorCode::TooLarge, "response body of " + std::to_string(cl) + " bytes exceeds the limit of " +
                                                   std::to_string(opts.max_body_bytes) + " bytes");
        }
        resp.body.reserve(static_cast<size_t>(cl));
        if (!reader->read_exact(static_cast<size_t>(cl), resp.body, e)) return e;
        self_delimited = true;
      } else {
        if (!reader->read_to_eof(resp.body, opts.max_body_bytes, e)) return e;
      }
    }

    resp.wire_bytes = resp.body.size();
    if (!resp.body.empty()) {
      const bool has_encoding = [&]() {
        for (const auto& kv : resp.headers) {
          if (kv.first == "content-encoding" && !trim_ows(kv.second).empty()) return true;
        }
        return false;
      }();
      if (has_encoding) {
        Head hh;
        hh.headers = resp.headers;
        std::string decoded;
        if (!decode_content(resp.body, hh, opts.max_body_bytes, decoded, e)) return e;
        resp.body = std::move(decoded);
      }
    }
    bool keep_alive = self_delimited && !reader->has_buffered() && resp.http_version == "1.1";
    for (const auto& kv : resp.headers) {
      if (kv.first != "connection") continue;
      std::string v = kv.second;
      for (char& c : v) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      }
      if (v.find("close") != std::string::npos) keep_alive = false;
      if (resp.http_version == "1.0" && v.find("keep-alive") != std::string::npos) keep_alive = self_delimited;
    }
    if (keep_alive) release_connection(std::move(conn), cur);
    resp.redirects = std::move(redirects);
    return resp;
  }
}

}  // namespace btui::net
