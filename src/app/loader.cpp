#include "app/loader.hpp"

#include <thread>
#include <utility>

namespace btui::app {

std::shared_ptr<LoadJob> start_fetch(const std::string& url) {
  auto job = std::make_shared<LoadJob>();
  net::RequestOptions opts;
  std::thread([job, url, opts]() {
    net::HttpClient client;
    const auto res = client.get(url, opts);
    FetchResult fr;
    if (res) {
      fr.ok = true;
      fr.response = *res;
      const std::string* ct = fr.response.header("content-type");
      fr.page = html::parse_page(fr.response.body, ct != nullptr ? std::string_view(*ct) : std::string_view());
    } else {
      fr.error = res.error();
    }
    std::lock_guard<std::mutex> lock(job->mu);
    job->result = std::move(fr);
    job->done = true;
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
