#include "app/loader.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "html/page.hpp"
#include "html/style.hpp"
#include "image/decode.hpp"
#include "net/http1.hpp"
#include "svg/svg.hpp"

namespace btui::app {

namespace {

constexpr size_t kMaxRemoteImages = 128;
constexpr size_t kMaxImageBytes = 4u * 1024u * 1024u;
constexpr int kImageTimeoutMs = 6000;   // per image, connect / idle / total
constexpr int kImageBudgetMs = 12000;   // whole page's image loading
constexpr size_t kImageWorkers = 8;
constexpr size_t kMaxStylesheets = 16;
constexpr size_t kCssWorkers = 4;
constexpr size_t kMaxStylesheetBytes = 1024u * 1024u;
constexpr int kCssTimeoutMs = 5000;
constexpr int kCssBudgetMs = 10000;
constexpr int kMaxCssImportDepth = 4;

bool is_http_url(std::string_view url) {
  const auto has_prefix = [url](std::string_view p) {
    if (url.size() < p.size()) return false;
    for (size_t i = 0; i < p.size(); ++i) {
      const char c = url[i];
      const char lc = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
      if (lc != p[i]) return false;
    }
    return true;
  };
  return has_prefix("http://") || has_prefix("https://");
}

bool ends_with_ci(std::string_view text, std::string_view suffix) {
  if (text.size() < suffix.size()) return false;
  const size_t off = text.size() - suffix.size();
  for (size_t i = 0; i < suffix.size(); ++i) {
    char c = text[off + i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != suffix[i]) return false;
  }
  return true;
}

// True when a CSS text can reference a fetchable image/asset. It skips
// comments and @font-face blocks (whose URLs are font files, never images)
// and ignores data:, #fragment and about:/blob: URLs. Used to avoid walking
// the whole document for matched background/list/content URLs on stylesheets
// that contain no such URLs at all (Wikis' inline styles, for example).
bool css_has_image_url(std::string_view css) {
  const auto lower_at = [&](size_t pos, std::string_view lit) {
    if (pos + lit.size() > css.size()) return false;
    for (size_t i = 0; i < lit.size(); ++i) {
      char c = css[pos + i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      if (c != lit[i]) return false;
    }
    return true;
  };
  const auto ident_char = [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
  };
  const auto skip_string = [&](size_t j) {
    const char q = css[j++];
    while (j < css.size()) {
      if (css[j] == '\\' && j + 1 < css.size()) {
        j += 2;
        continue;
      }
      if (css[j] == q) return j + 1;
      ++j;
    }
    return j;
  };
  size_t i = 0;
  while (i < css.size()) {
    if (css[i] == '/' && i + 1 < css.size() && css[i + 1] == '*') {
      i += 2;
      while (i + 1 < css.size() && !(css[i] == '*' && css[i + 1] == '/')) ++i;
      i = i + 1 < css.size() ? i + 2 : css.size();
      continue;
    }
    if (css[i] == '@' && lower_at(i, "@font-face") &&
        (i + 10 >= css.size() || !ident_char(css[i + 10]))) {
      size_t j = i + 10;
      while (j < css.size() && css[j] != '{' && css[j] != ';' && css[j] != '}') {
        if (css[j] == '/' && j + 1 < css.size() && css[j + 1] == '*') {
          j += 2;
          while (j + 1 < css.size() && !(css[j] == '*' && css[j + 1] == '/')) ++j;
          j = j + 1 < css.size() ? j + 2 : css.size();
          continue;
        }
        if (css[j] == '"' || css[j] == '\'') {
          j = skip_string(j);
          continue;
        }
        ++j;
      }
      if (j < css.size() && css[j] == '{') {
        int depth = 0;
        while (j < css.size()) {
          if (css[j] == '/' && j + 1 < css.size() && css[j + 1] == '*') {
            j += 2;
            while (j + 1 < css.size() && !(css[j] == '*' && css[j + 1] == '/')) ++j;
            j = j + 1 < css.size() ? j + 2 : css.size();
            continue;
          }
          if (css[j] == '"' || css[j] == '\'') {
            j = skip_string(j);
            continue;
          }
          if (css[j] == '{') ++depth;
          else if (css[j] == '}') {
            --depth;
            if (depth == 0) {
              ++j;
              break;
            }
          }
          ++j;
        }
        i = j;
        continue;
      }
      i = j > i ? j : i + 1;
      continue;
    }
    if ((css[i] == 'u' || css[i] == 'U') && lower_at(i, "url(") &&
        (i == 0 || !ident_char(css[i - 1]))) {
      size_t j = i + 4;
      while (j < css.size() && (css[j] == ' ' || css[j] == '\t' || css[j] == '\n' || css[j] == '\r' || css[j] == '\f')) ++j;
      const char q = j < css.size() && (css[j] == '"' || css[j] == '\'') ? css[j++] : 0;
      while (j < css.size() && (css[j] == ' ' || css[j] == '\t' || css[j] == '\n' || css[j] == '\r' || css[j] == '\f')) ++j;
      const size_t start = j;
      while (j < css.size()) {
        if (q != 0 && css[j] == q) break;
        if (q == 0 && (css[j] == ')' || css[j] == ' ' || css[j] == '\t' || css[j] == '\n' || css[j] == '\r' || css[j] == '\f')) break;
        ++j;
      }
      const std::string_view raw = css.substr(start, j - start);
      if (!raw.empty() && raw[0] != '#' && !lower_at(start, "data:") && !lower_at(start, "about:") &&
          !lower_at(start, "blob:")) {
        return true;
      }
      i = j < css.size() ? j + 1 : css.size();
      continue;
    }
    ++i;
  }
  return false;
}

void publish_image(LoadJob& job, const std::string& url, html::ImageResource res) {
  std::lock_guard<std::mutex> lock(job.mu);
  ResourceUpdate up;
  up.url = url;
  up.image = std::move(res);
  job.updates.push_back(std::move(up));
  ++job.resource_revision;
}

void publish_stylesheet(LoadJob& job, const std::string& url, std::string css) {
  std::lock_guard<std::mutex> lock(job.mu);
  ResourceUpdate up;
  up.url = url;
  up.is_stylesheet = true;
  up.css = std::move(css);
  job.updates.push_back(std::move(up));
  ++job.resource_revision;
}

void publish_stylesheet_failed(LoadJob& job, const std::string& url) {
  std::lock_guard<std::mutex> lock(job.mu);
  ResourceUpdate up;
  up.url = url;
  up.is_stylesheet = true;
  up.failed = true;
  job.updates.push_back(std::move(up));
  ++job.resource_revision;
}

// Fetches the document's remote <img src> images (PNG/GIF/JPEG/SVG) and
// decodes them. Runs on background worker threads while the page is already
// displayed; each finished image bumps the resource revision so the UI can redraw.
void fetch_page_images(const std::vector<std::string>& requested, LoadJob& job) {
  std::vector<std::string> urls;
  urls.reserve(requested.size());
  for (const std::string& url : requested) {
    if (is_http_url(url)) urls.push_back(url);
  }
  if (urls.empty()) return;

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kImageBudgetMs);
  std::atomic<size_t> next{0};

  // CDNs such as BBC append .webp to a JPEG/PNG URL. Our decoder cannot read
  // WebP, so when the pre-.webp suffix is a decodable format (pic.jpg.webp)
  // request the original JPEG/PNG first and avoid a wasted WebP transfer and
  // failed decode. Other .webp URLs keep the original-first order with a
  // suffix-less fallback (e.g. /photo.webp -> /photo).
  const auto image_candidates = [](const std::string& url) {
    std::vector<std::string> out;
    const size_t query = url.find_first_of("?#");
    const std::string_view path = std::string_view(url).substr(0, query);
    if (path.size() < 5 || !ends_with_ci(path, ".webp")) {
      out.push_back(url);
      return out;
    }
    const std::string_view stem = path.substr(0, path.size() - 5);
    const size_t dot = stem.rfind('.');
    const size_t slash = stem.rfind('/');
    const bool decodable_stem = dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash) &&
                                (ends_with_ci(stem, ".jpg") || ends_with_ci(stem, ".jpeg") ||
                                 ends_with_ci(stem, ".png") || ends_with_ci(stem, ".gif"));
    if (query == std::string_view::npos) {
      const std::string alt(stem);
      if (decodable_stem) {
        out.push_back(alt);
        out.push_back(url);
      } else {
        out.push_back(url);
        out.push_back(alt);
      }
      return out;
    }
    const std::string alt = std::string(stem) + url.substr(query);
    if (decodable_stem) {
      out.push_back(alt);
      out.push_back(url);
    } else {
      out.push_back(url);
      out.push_back(alt);
    }
    return out;
  };

  const auto worker = [&]() {
    for (;;) {
      const size_t idx = next.fetch_add(1);
      if (idx >= urls.size()) return;
      html::ImageResource res;
      const std::vector<std::string> candidates = image_candidates(urls[idx]);
      for (const std::string& candidate : candidates) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
          if (res.error.empty()) res.error = "timed out";
          break;
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int ms = static_cast<int>(std::max<long long>(250, std::min<long long>(left, kImageTimeoutMs)));
        net::RequestOptions ro;
        ro.connect_timeout_ms = ms;
        ro.idle_timeout_ms = ms;
        ro.total_timeout_ms = ms;
        ro.max_body_bytes = kMaxImageBytes;
        ro.headers.emplace_back("Accept", "image/png,image/gif,image/jpeg,image/svg+xml,*/*;q=0.8");
        net::HttpClient client;
        const auto got = client.get(candidate, ro);
        if (!got) {
          res.error = got.error().message.empty() ? "fetch failed" : got.error().message;
          continue;
        }
        if (got->status < 200 || got->status >= 300) {
          res.error = "HTTP " + std::to_string(got->status);
          continue;
        }
        auto img = std::make_shared<image::Image>();
        std::string err;
        const std::string ctype = got->header_or("content-type", "");
        const bool maybe_svg = ctype.find("svg") != std::string::npos || svg::looks_like_svg(got->body);
        if (image::decode_image(got->body, *img, err)) {
          res.image = std::move(img);
          res.error.clear();
          break;
        }
        if (maybe_svg && svg::decode_image(got->body, *img, err)) {
          res.image = std::move(img);
          res.error.clear();
          break;
        }
        res.error = err.empty() ? "unknown image format" : err;
      }
      publish_image(job, urls[idx], std::move(res));
    }
  };

  const size_t nthreads = std::min(kImageWorkers, urls.size());
  std::vector<std::thread> threads;
  threads.reserve(nthreads);
  for (size_t i = 0; i < nthreads; ++i) threads.emplace_back(worker);
  for (auto& t : threads) t.join();
}

// Fetches linked stylesheets and their top-level @imports on a small worker
// pool, in parallel with image loading.
void fetch_page_stylesheets(const std::vector<std::string>& initial, LoadJob& job,
                            std::vector<std::string>& mask_urls, const html::Document* doc,
                            html::Encoding environment) {
  if (initial.empty()) return;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kCssBudgetMs);
  struct Pending {
    std::string url;
    int depth = 0;
    html::Encoding environment = html::Encoding::Utf8;
  };
  std::mutex mu;
  std::condition_variable cv;
  std::deque<Pending> queue;
  std::set<std::string> seen;
  size_t active = 0;
  size_t started = 0;
  for (const std::string& u : initial) {
    if (queue.size() >= kMaxStylesheets) break;
    if (seen.insert(u).second) queue.push_back(Pending{u, 0, environment});
  }
  if (queue.empty()) return;

  const auto worker = [&]() {
    for (;;) {
      Pending cur;
      {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&] { return !queue.empty() || active == 0 || started >= kMaxStylesheets; });
        if (queue.empty() || started >= kMaxStylesheets) return;
        cur = std::move(queue.front());
        queue.pop_front();
        ++active;
        ++started;
      }
      const auto now = std::chrono::steady_clock::now();
      bool fetched = false;
      std::string body;
      html::Encoding used_environment = cur.environment;
      if (now < deadline) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int ms = static_cast<int>(std::max<long long>(250, std::min<long long>(left, kCssTimeoutMs)));
        net::RequestOptions ro;
        ro.connect_timeout_ms = ms;
        ro.idle_timeout_ms = ms;
        ro.total_timeout_ms = ms;
        ro.max_body_bytes = kMaxStylesheetBytes;
        net::HttpClient client;
        const auto got = client.get(cur.url, ro);
        if (got && got->status >= 200 && got->status < 300) {
          const std::string ctype = got->header_or("content-type", "");
          html::CssDecodeResult decoded = html::decode_stylesheet(got->body, ctype, cur.environment);
          body = std::move(decoded.text);
          used_environment = decoded.encoding;
          fetched = true;
        }
      }
      std::vector<std::string> imports;
      if (fetched) {
        // Publish the stylesheet before scanning the document for CSS image
        // assets: matching every rule against every element can take hundreds
        // of milliseconds and must not delay the page's styles.
        publish_stylesheet(job, cur.url, body);
        if (cur.depth < kMaxCssImportDepth) imports = html::collect_import_urls(body, cur.url);
        std::vector<std::string> assets = html::collect_mask_urls(body, cur.url);
        if (doc != nullptr && css_has_image_url(body)) {
          html::StyleSheet sheet;
          sheet.add_css(body, html::MediaContext{}, cur.url, nullptr);
          for (std::string& u : sheet.used_background_urls(*doc)) assets.push_back(std::move(u));
          for (std::string& u : sheet.used_list_image_urls(*doc)) assets.push_back(std::move(u));
          for (std::string& u : sheet.used_content_urls(*doc)) assets.push_back(std::move(u));
          for (std::string& u : sheet.used_counter_style_image_urls(*doc)) assets.push_back(std::move(u));
        } else if (doc == nullptr) {
          for (std::string& u : html::collect_background_urls(body, cur.url)) assets.push_back(std::move(u));
          for (std::string& u : html::collect_list_image_urls(body, cur.url)) assets.push_back(std::move(u));
          for (std::string& u : html::collect_content_urls(body, cur.url)) assets.push_back(std::move(u));
          for (std::string& u : html::collect_counter_style_urls(body, cur.url)) assets.push_back(std::move(u));
        }
        if (!assets.empty()) {
          std::lock_guard<std::mutex> lock(job.mu);
          for (std::string& m : assets) mask_urls.push_back(std::move(m));
        }
      } else {
        publish_stylesheet_failed(job, cur.url);
      }
      {
        std::lock_guard<std::mutex> lock(mu);
        --active;
        if (fetched && cur.depth < kMaxCssImportDepth) {
          for (const std::string& imp : imports) {
            if (started + queue.size() + active >= kMaxStylesheets) break;
            if (seen.insert(imp).second) queue.push_back(Pending{imp, cur.depth + 1, used_environment});
          }
        }
        cv.notify_all();
      }
    }
  };

  const size_t nthreads = std::min(kCssWorkers, std::max<size_t>(2, initial.size()));
  std::vector<std::thread> threads;
  threads.reserve(nthreads);
  for (size_t i = 0; i < nthreads; ++i) threads.emplace_back(worker);
  for (auto& t : threads) t.join();
}

void finish_job(const std::shared_ptr<LoadJob>& job, net::Result<net::Response> res) {
  FetchResult fr;
  std::vector<std::string> image_urls;
  std::vector<std::string> initial_css;
  bool html = false;
  if (res) {
    fr.ok = true;
    fr.response = *res;
    const std::string* ct = fr.response.header("content-type");
    fr.page = html::parse_page(fr.response.body, ct != nullptr ? std::string_view(*ct) : std::string_view());
    if (fr.page.is_html) {
      html = true;
      const std::string doc_url = fr.response.url.serialize();
      image_urls = html::collect_image_urls(fr.page.doc, doc_url);
      if (image_urls.size() > kMaxRemoteImages) image_urls.resize(kMaxRemoteImages);
      initial_css = html::collect_stylesheet_links(fr.page.doc, doc_url);
      const std::string base = html::document_base_url(fr.page.doc, doc_url);
      for (const std::string& inline_css : html::collect_inline_css_texts(fr.page.doc)) {
        for (const std::string& imp : html::collect_import_urls(inline_css, base)) initial_css.push_back(imp);
        auto add_image = [&](const std::string& u) {
          if (image_urls.size() >= kMaxRemoteImages) return;
          if (!is_http_url(u)) return;
          if (std::find(image_urls.begin(), image_urls.end(), u) == image_urls.end()) image_urls.push_back(u);
        };
        for (const std::string& u : html::collect_mask_urls(inline_css, base)) add_image(u);
        for (const std::string& u : html::collect_background_urls(inline_css, base)) add_image(u);
        if (css_has_image_url(inline_css)) {
          html::StyleSheet inline_sheet;
          inline_sheet.add_css(inline_css, html::MediaContext{}, base, nullptr);
          for (const std::string& u : inline_sheet.used_list_image_urls(fr.page.doc)) add_image(u);
          for (const std::string& u : inline_sheet.used_content_urls(fr.page.doc)) add_image(u);
          for (const std::string& u : inline_sheet.used_counter_style_image_urls(fr.page.doc)) add_image(u);
        }
        for (const std::string& u : html::collect_counter_style_urls(inline_css, base)) add_image(u);
      }
    }
  } else {
    fr.error = res.error();
  }
  const bool has_resources = html && (!image_urls.empty() || !initial_css.empty());
  std::unique_ptr<html::Document> filter_doc;
  html::Encoding css_environment = html::Encoding::Utf8;
  if (!initial_css.empty()) {
    filter_doc = html::clone_document(fr.page.doc);
    if (!fr.page.charset.empty()) {
      if (const auto enc = html::encoding_from_label(fr.page.charset)) css_environment = *enc;
    }
  }
  {
    std::lock_guard<std::mutex> lock(job->mu);
    job->result = std::move(fr);
    job->document_ready = true;
    if (!has_resources) job->done = true;
  }
  if (!has_resources) return;

  // Stylesheets and images load at the same time; the page is already usable.
  std::vector<std::string> mask_urls;
  std::thread css_thread;
  if (!initial_css.empty()) {
    css_thread = std::thread([job, css = std::move(initial_css), &mask_urls,
                              doc = std::move(filter_doc), css_environment]() {
      fetch_page_stylesheets(css, *job, mask_urls, doc.get(), css_environment);
    });
  }
  if (!image_urls.empty()) fetch_page_images(image_urls, *job);
  if (css_thread.joinable()) css_thread.join();
  // CSS mask images found in stylesheets are fetched after the CSS arrives.
  std::vector<std::string> extra_images;
  for (const std::string& u : mask_urls) {
    if (!is_http_url(u)) continue;
    if (std::find(image_urls.begin(), image_urls.end(), u) != image_urls.end()) continue;
    if (std::find(extra_images.begin(), extra_images.end(), u) != extra_images.end()) continue;
    if (image_urls.size() + extra_images.size() >= kMaxRemoteImages) break;
    extra_images.push_back(u);
  }
  if (!extra_images.empty()) fetch_page_images(extra_images, *job);

  std::lock_guard<std::mutex> lock(job->mu);
  job->done = true;
}
}  // namespace

std::shared_ptr<LoadJob> start_fetch(const std::string& url) {
  auto job = std::make_shared<LoadJob>();
  net::RequestOptions opts;
  std::thread([job, url, opts]() {
    net::HttpClient client;
    finish_job(job, client.get(url, opts));
  }).detach();
  return job;
}

std::shared_ptr<LoadJob> start_fetch_post(const std::string& url, const std::string& body) {
  auto job = std::make_shared<LoadJob>();
  std::thread([job, url, body]() {
    net::HttpClient client;
    finish_job(job, client.post(url, body));
  }).detach();
  return job;
}

bool fetch_done(LoadJob& job) {
  std::lock_guard<std::mutex> lock(job.mu);
  return job.done;
}

bool take_fetch(LoadJob& job, FetchResult& out) {
  std::lock_guard<std::mutex> lock(job.mu);
  if (!job.document_ready || job.result_taken) return false;
  out = std::move(job.result);
  job.result_taken = true;
  return true;
}

bool take_resources(LoadJob& job, uint64_t& seen_revision, std::vector<ResourceUpdate>& out) {
  std::lock_guard<std::mutex> lock(job.mu);
  if (job.resource_revision == seen_revision) return false;
  seen_revision = job.resource_revision;
  out = std::move(job.updates);
  job.updates.clear();
  return true;
}

}  // namespace btui::app
