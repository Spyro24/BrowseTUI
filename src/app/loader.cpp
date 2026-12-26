#include "app/loader.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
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

namespace btui::app {

namespace {

constexpr size_t kMaxRemoteImages = 16;
constexpr size_t kMaxImageBytes = 4u * 1024u * 1024u;
constexpr int kImageTimeoutMs = 6000;   // per image, connect / idle / total
constexpr int kImageBudgetMs = 12000;   // whole page's image loading
constexpr size_t kImageWorkers = 4;
constexpr size_t kMaxStylesheets = 16;
constexpr size_t kMaxStylesheetBytes = 1024u * 1024u;
constexpr int kCssTimeoutMs = 5000;
constexpr int kCssBudgetMs = 10000;
constexpr int kMaxCssImportDepth = 4;

// Fetches the document's remote <img src> images (PNG/GIF) and decodes them
// into page.images. Runs on the fetch thread after the HTML is parsed; the
// whole batch is bounded by a time budget so a dead image host cannot stall
// the page forever.
void fetch_page_images(const std::string& document_url, html::PageContent& page) {
  std::vector<std::string> urls = html::collect_image_urls(page.doc, document_url);
  if (urls.size() > kMaxRemoteImages) urls.resize(kMaxRemoteImages);
  if (urls.empty()) return;

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kImageBudgetMs);
  std::atomic<size_t> next{0};
  std::mutex mu;

  const auto worker = [&]() {
    for (;;) {
      const size_t idx = next.fetch_add(1);
      if (idx >= urls.size()) return;
      html::ImageResource res;
      const auto now = std::chrono::steady_clock::now();
      if (now >= deadline) {
        res.error = "timed out";
      } else {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int ms = static_cast<int>(std::max<long long>(250, std::min<long long>(left, kImageTimeoutMs)));
        net::RequestOptions ro;
        ro.connect_timeout_ms = ms;
        ro.idle_timeout_ms = ms;
        ro.total_timeout_ms = ms;
        ro.max_body_bytes = kMaxImageBytes;
        net::HttpClient client;
        const auto got = client.get(urls[idx], ro);
        if (!got) {
          res.error = got.error().message.empty() ? "fetch failed" : got.error().message;
        } else if (got->status < 200 || got->status >= 300) {
          res.error = "HTTP " + std::to_string(got->status);
        } else {
          auto img = std::make_shared<image::Image>();
          std::string err;
          if (image::decode_image(got->body, *img, err)) {
            res.image = std::move(img);
          } else {
            res.error = std::move(err);
          }
        }
      }
      std::lock_guard<std::mutex> lock(mu);
      page.images.emplace(urls[idx], std::move(res));
    }
  };

  const size_t nthreads = std::min(kImageWorkers, urls.size());
  std::vector<std::thread> threads;
  threads.reserve(nthreads);
  for (size_t i = 0; i < nthreads; ++i) threads.emplace_back(worker);
  for (auto& t : threads) t.join();
}

// Fetches the document's linked stylesheets and their top-level @imports into
// page.stylesheets (resolved absolute URL -> CSS text). Bounded in count, size
// and time so a slow CSS host cannot stall the page forever.
void fetch_page_stylesheets(const std::string& document_url, html::PageContent& page) {
  std::vector<std::string> initial = html::collect_stylesheet_links(page.doc, document_url);
  const std::string base = html::document_base_url(page.doc, document_url);
  for (const std::string& inline_css : html::collect_inline_css_texts(page.doc)) {
    for (const std::string& imp : html::collect_import_urls(inline_css, base)) initial.push_back(imp);
  }
  if (initial.empty()) return;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kCssBudgetMs);
  struct Pending {
    std::string url;
    int depth = 0;
  };
  std::vector<Pending> queue;
  for (const std::string& u : initial) queue.push_back(Pending{u, 0});
  std::set<std::string> seen;
  size_t head = 0;
  while (head < queue.size() && page.stylesheets.size() < kMaxStylesheets) {
    const Pending cur = queue[head++];
    if (!seen.insert(cur.url).second) continue;
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) break;
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    const int ms = static_cast<int>(std::max<long long>(250, std::min<long long>(left, kCssTimeoutMs)));
    net::RequestOptions ro;
    ro.connect_timeout_ms = ms;
    ro.idle_timeout_ms = ms;
    ro.total_timeout_ms = ms;
    ro.max_body_bytes = kMaxStylesheetBytes;
    net::HttpClient client;
    const auto got = client.get(cur.url, ro);
    if (!got || got->status < 200 || got->status >= 300) continue;
    page.stylesheets[cur.url] = got->body;
    if (cur.depth < kMaxCssImportDepth) {
      for (const std::string& imp : html::collect_import_urls(got->body, cur.url)) {
        queue.push_back(Pending{imp, cur.depth + 1});
      }
    }
  }
}

void finish_job(const std::shared_ptr<LoadJob>& job, net::Result<net::Response> res) {
  FetchResult fr;
  if (res) {
    fr.ok = true;
    fr.response = *res;
    const std::string* ct = fr.response.header("content-type");
    fr.page = html::parse_page(fr.response.body, ct != nullptr ? std::string_view(*ct) : std::string_view());
    if (fr.page.is_html) {
      const std::string doc_url = fr.response.url.serialize();
      fetch_page_stylesheets(doc_url, fr.page);
      fetch_page_images(doc_url, fr.page);
    }
  } else {
    fr.error = res.error();
  }
  std::lock_guard<std::mutex> lock(job->mu);
  job->result = std::move(fr);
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
  if (!job.done) return false;
  out = std::move(job.result);
  return true;
}

}  // namespace btui::app
