#pragma once

// Per-document scripting session: owns a mutable copy of the parsed HTML
// document, a JavaScript runtime with DOM/web-API bindings, timers, and
// asynchronous fetch/XHR/script workers. The browser drives it with tick().
#include <cstdint>
#include <memory>
#include <map>
#include <string>
#include <vector>

#include "html/dom.hpp"
#include "html/font_face.hpp"
#include "html/style.hpp"

namespace btui::dom {

// Starts parsing the DOM/JS bootstrap script on a background thread so the
// first scripted page does not pay the parse cost after the document arrives.
void prewarm_script_runtime();

using StorageMap = std::map<std::string, std::string>;

enum class NavKind { Navigate, Back, Forward, Reload, PushState, ReplaceState };

struct Navigation {
  NavKind kind = NavKind::Navigate;
  std::string url;   // absolute URL for Navigate/PushState/ReplaceState
  int delta = 0;     // for Back/Forward
  bool replace = false;  // location.replace()
};

class ScriptSession {
 public:
  // Clones source_doc into the live DOM. document_url is the page URL used for
  // origin checks, document.URL and relative URL resolution. Optional maps
  // share Web Storage between sessions; without them each session owns fresh
  // storage.
  ScriptSession(const html::Document& source_doc, std::string document_url,
                std::shared_ptr<StorageMap> local_storage = nullptr,
                std::shared_ptr<StorageMap> session_storage = nullptr);
  ~ScriptSession();
  ScriptSession(const ScriptSession&) = delete;
  ScriptSession& operator=(const ScriptSession&) = delete;

  // Enables document scripts (runs parser-blocking inline scripts immediately
  // and starts external script fetches).
  void start();
  // Runs due scripts/timers, delivers completed fetch/XHR requests and fires
  // DOMContentLoaded/load. Safe to call every UI iteration.
  void tick();

  // True when asynchronous work (fetches, external scripts or timers) is
  // pending. next_timeout_ms is -1 when there is none, otherwise milliseconds
  // until tick() has work to do (0 is clamped to 1).
  bool has_pending_work() const;
  int next_timeout_ms() const;

  html::Document* document() const;
  html::WebFontRegistry* font_registry() const;
  const std::string& url() const;
  uint64_t revision() const;  // bumps on every observable DOM/title change
  std::string title() const;
  std::vector<Navigation> take_navigations();
  // Script errors collected since the session started (diagnostics).
  const std::vector<std::string>& errors() const;

  // Dispatches a cancelable, bubbling event at a node from the browser
  // (e.g. a click). Returns false when a listener called preventDefault.
  bool dispatch_event(const html::Node* target, const std::string& type,
                      bool bubbles = true, bool cancelable = true);
  // Dispatches a trusted mouse/pointer event with viewport coordinates in CSS
  // pixels. Returns false when a listener called preventDefault.
  bool dispatch_mouse_event(const html::Node* target, const std::string& type,
                            int client_x, int client_y, int button = 0, int buttons = 0,
                            bool shift = false, bool ctrl = false, bool alt = false,
                            bool bubbles = true, bool cancelable = true);
  // Dispatches a click event and runs the element's default action (links
  // navigate or run javascript: URLs, checkboxes toggle, buttons submit).
  // When client_x >= 0 the click event carries viewport coordinates (CSS px)
  // and mouse button/modifier state. Returns false when a listener cancelled
  // the default action.
  bool click_node(const html::Node* target, int client_x = -1, int client_y = -1, int button = 0,
                  bool shift = false, bool ctrl = false, bool alt = false);
  // Updates document.URL after a same-document history traversal.
  void set_document_url(const std::string& url);
  // Updates the CSS/media viewport in terminal cells.
  void set_viewport(int width, int height);
  // With defer_link_events the load/error events are queued for the next
  // tick slices instead of running synchronously inside the setter.
  void set_external_css(std::map<std::string, std::string> css, bool defer_link_events = false);
  // Page scroll/viewport metrics exposed to script as CSS pixels.
  void set_scroll_state(int scroll_x_px, int scroll_y_px, int viewport_w_px,
                        int viewport_h_px, int content_height_px, int content_width_px = 0);
  // Page scroll requested by window.scrollTo/scrollBy from script.
  bool take_page_scroll_request(int& scroll_x_px, int& scroll_y_px);
  // Dispatches a load/error event for matching stylesheet links.
  void notify_stylesheet_loaded(const std::string& href, bool ok);
  // Per-element scroll offsets (CSS pixels) for nested scroll containers.
  void set_scroll_offset_node(const html::Node* node, int scroll_left_px, int scroll_top_px);
  std::map<const html::Node*, std::pair<int, int>> scroll_offsets_cells() const;
  // CSS text overrides produced by CSSOM edits to linked sheets, keyed by the
  // owning <link> element so two links to one URL stay independent.
  const std::map<const html::Node*, std::string>& link_css_overrides() const;
  // Custom properties registered through CSS.registerProperty in this session.
  const std::map<std::string, html::PropertyRegistration>& registered_properties() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace btui::dom
