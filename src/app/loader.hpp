#pragma once

#include <memory>
#include <mutex>
#include <string>

#include "html/page.hpp"
#include "net/error.hpp"
#include "net/http1.hpp"

namespace btui::app {

// Outcome of one background fetch: either a full response or a network error.
struct FetchResult {
  bool ok = false;
  net::Response response;  // valid when ok
  net::Error error;        // valid when !ok
  html::PageContent page;  // parsed HTML view of response.body when it is HTML
};

// One in-flight fetch, shared between the UI thread and the fetch thread.
// The fetch thread fills result under mu and then sets done; the UI polls
// done (never blocks) and takes the result once.
struct LoadJob {
  std::mutex mu;
  bool done = false;
  FetchResult result;
};

// Starts fetching url (http/https) on a detached background thread and returns
// immediately. The job keeps itself alive until it finishes.
std::shared_ptr<LoadJob> start_fetch(const std::string& url);

// Same as start_fetch, but sends an application/x-www-form-urlencoded POST
// with body (form submission). Redirects follow the usual POST rules.
std::shared_ptr<LoadJob> start_fetch_post(const std::string& url, const std::string& body);

// Non-blocking check for completion.
bool fetch_done(LoadJob& job);

// Moves the finished result into out. Returns false (and leaves out untouched)
// while the fetch is still running.
bool take_fetch(LoadJob& job, FetchResult& out);

}  // namespace btui::app
