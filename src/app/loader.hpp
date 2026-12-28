#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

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

// Subresources fetched after the HTML document itself is parsed. The UI owns
// one PageResources and applies ResourceUpdate snapshots from the fetcher.
struct PageResources {
  std::map<std::string, html::ImageResource> images;
  std::map<std::string, std::string> stylesheets;
  std::vector<std::string> failed_stylesheets;
};

// One subresource update produced by a fetch thread and consumed by the UI.
struct ResourceUpdate {
  std::string url;
  bool is_stylesheet = false;
  bool failed = false;
  std::string css;
  html::ImageResource image;
};

// One in-flight fetch, shared between the UI thread and the fetch threads.
// The main document is published first (document_ready) so the page can be
// shown and used immediately; stylesheets and images follow in the background
// as pending updates under mu, bumping resource_revision. done means
// everything has finished.
struct LoadJob {
  std::mutex mu;
  bool document_ready = false;
  bool result_taken = false;
  bool done = false;
  FetchResult result;
  std::vector<ResourceUpdate> updates;
  uint64_t resource_revision = 0;
};

// Starts fetching url (http/https) on a detached background thread and returns
// immediately. The job keeps itself alive until it finishes.
std::shared_ptr<LoadJob> start_fetch(const std::string& url);

// Same as start_fetch, but sends an application/x-www-form-urlencoded POST
// with body (form submission). Redirects follow the usual POST rules.
std::shared_ptr<LoadJob> start_fetch_post(const std::string& url, const std::string& body);

// Non-blocking check for completion of all work (document and subresources).
bool fetch_done(LoadJob& job);

// Moves the parsed document result into out once it is ready (the response
// arrived), even if stylesheets or images are still loading. Returns false
// while the document is not ready or after it was taken.
bool take_fetch(LoadJob& job, FetchResult& out);

// Moves the resource updates published since seen_revision into out, and
// updates seen_revision. Returns false when nothing changed.
bool take_resources(LoadJob& job, uint64_t& seen_revision, std::vector<ResourceUpdate>& out);

}  // namespace btui::app
