#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <chrono>
#include <functional>
#include <regex>
#include <string_view>
#include <thread>
#include <type_traits>

#include "line_finder.h"
#include "third_party/httplib.h"
#include "third_party/nlohmann/json.hpp"
#include "web_assets.h"
#include "web_server.h"

static_assert(std::is_convertible_v<decltype(web_assets::INDEX_HTML), const char *>);
static_assert(sizeof(web_assets::INDEX_HTML) ==
              web_assets::INDEX_HTML_VIEW.size() + 1);
static_assert(!web_assets::INDEX_HTML_VIEW.empty());

namespace {
int PickFreePort() {
  int fd = ::socket(AF_INET6, SOCK_STREAM, 0);
  if (fd >= 0) {
    sockaddr_in6 addr6{};
    addr6.sin6_family = AF_INET6;
    addr6.sin6_addr = in6addr_any;
    addr6.sin6_port = 0;
    socklen_t len = sizeof(addr6);
    if (::bind(fd, reinterpret_cast<sockaddr *>(&addr6), len) == 0 &&
        ::getsockname(fd, reinterpret_cast<sockaddr *>(&addr6), &len) == 0) {
      int port = ntohs(addr6.sin6_port);
      ::close(fd);
      return port;
    }
    ::close(fd);
  }
  fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  socklen_t len = sizeof(addr);
  ::bind(fd, reinterpret_cast<sockaddr *>(&addr), len);
  ::getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len);
  int port = ntohs(addr.sin_port);
  ::close(fd);
  return port;
}

const char *kNodeVmDomHelperJs = R"JS(
const fs = require("fs");
const vm = require("vm");
const staticDir = process.cwd().endsWith("/build")
  ? "../web/static"
  : "web/static";

function createMockElement(id = "", opts = {}) {
  const listeners = {};
  const initClasses = opts.initialClasses || [];
  return {
    id, value: "", checked: true, disabled: false, title: "",
    textContent: "", _innerHTML: "", className: "",
    width: 420, height: 260,
    get innerHTML() { return this._innerHTML; },
    set innerHTML(v) {
      this._innerHTML = String(v);
      if (v === "") this.children = [];
    },
    style: { width: "", props: {}, setProperty(k, v) { this.props[k] = v; } },
    dataset: {}, children: [],
    classList: {
      _set: new Set(initClasses),
      add(...c) { c.forEach(x => this._set.add(x)); },
      remove(...c) { c.forEach(x => this._set.delete(x)); },
      toggle(c, f) {
        if (f === undefined) {
          if (this._set.has(c)) this._set.delete(c); else this._set.add(c);
        } else if (f) this._set.add(c); else this._set.delete(c);
      },
      contains(c) { return this._set.has(c); }
    },
    appendChild(ch) { this.children.push(ch); return ch; },
    removeChild(ch) {
      const idx = this.children.indexOf(ch);
      if (idx >= 0) this.children.splice(idx, 1);
      return ch;
    },
    addEventListener(ev, fn) { (listeners[ev] = listeners[ev] || []).push(fn); },
    click() {
      (listeners.click || []).forEach(fn => fn({ stopPropagation() {}, preventDefault() {} }));
    },
    async trigger(ev, e = {}) {
      for (const fn of (listeners[ev] || [])) await fn(e);
    },
    focus() {}, setAttribute() {},
    getBoundingClientRect() {
      return { left: 0, top: 0, right: 500, bottom: 500, width: 500, height: 500 };
    },
    getContext() {
      const noop = () => {};
      return {
        fillStyle: "", strokeStyle: "", lineWidth: 1, font: "",
        fillRect: noop, strokeRect: noop, fillText: noop, clearRect: noop,
        save: noop, restore: noop, translate: noop, scale: noop, rotate: noop,
        drawImage: noop, setLineDash: noop, beginPath: noop, moveTo: noop,
        lineTo: noop, stroke: noop, arc: noop, fill: noop,
        getImageData: (x, y, w, h) => ({
          width: w, height: h, data: new Uint8ClampedArray(w * h * 4).fill(255)
        })
      };
    },
    querySelector(sel) {
      if (sel === "tbody") {
        if (!this._tbody) this._tbody = createMockElement("tbody", opts);
        return this._tbody;
      }
      return createMockElement(sel, opts);
    },
    querySelectorAll() { return []; }
  };
}

function createDomSandbox(extra = {}, opts = {}) {
  const elements = {};
  const makeEl = (id = "") => createMockElement(id, opts);
  const getEl = (id) => (elements[id] || (elements[id] = makeEl(id)));
  const sb = Object.assign({
    console, setTimeout, clearTimeout, setInterval, clearInterval,
    requestAnimationFrame: (fn) => fn(),
    performance: { now: () => 0 },
    URLSearchParams, TextDecoder, TextEncoder, Buffer,
    Uint8Array, Uint8ClampedArray, Float32Array, Float64Array, Int32Array,
    Math, Set, Map, Array, String, Number, Boolean, Object, Promise,
    navigator: { sendBeacon: () => true },
    window: {
      location: { search: "", hash: "", hostname: "localhost" },
      addEventListener() {}, dispatchEvent() {}
    },
    localStorage: { getItem: () => null, setItem: () => {} },
    document: {
      body: makeEl("body"), head: makeEl("head"),
      getElementById: getEl, querySelector: () => makeEl(), querySelectorAll: () => [],
      createElement: (tag) => makeEl(tag), createElementNS: (ns, tag) => makeEl(tag),
      addEventListener() {}
    }
  }, extra);
  vm.createContext(sb);
  return { sb, getEl, makeEl, elements };
}
)JS";

int RunNodeVmScript(const std::string &script_body) {
  if (std::system("command -v node >/dev/null 2>&1") != 0) {
    return 0;
  }
  std::string cmd = "node << 'NODE_EOF'\n";
  cmd += kNodeVmDomHelperJs;
  cmd += "\n";
  cmd += script_body;
  cmd += "\nNODE_EOF\n";
  return std::system(cmd.c_str());
}
}  // namespace

TEST(ServerTest, WebServerHealthAndStaticAssets) {
  int port = PickFreePort();
  WebServer server("127.0.0.1", port);
  ASSERT_TRUE(server.Start(/*async=*/true));

  // Allow server thread to initialize
  std::this_thread::sleep_for(std::chrono::milliseconds(150));

  httplib::Client client("127.0.0.1", port);
  client.set_keep_alive(false);

  // Test static HTML serving
  auto res_index = client.Get("/");
  ASSERT_TRUE(res_index);
  ASSERT_TRUE(res_index->status == 200);
  ASSERT_EQ(res_index->body.size(), web_assets::INDEX_HTML_VIEW.size());
  ASSERT_EQ(res_index->body, web_assets::INDEX_HTML_VIEW);
  ASSERT_NE(res_index->body.find("♠"), std::string::npos);
  ASSERT_NE(res_index->body.find("📥"), std::string::npos);
  ASSERT_NE(res_index->body.find("📋 Pick Board"), std::string::npos);
  ASSERT_NE(res_index->body.find("—"), std::string::npos);
  ASSERT_TRUE(res_index->body.find("Bridge High Line Solver") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("traceHandInput") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("traceHandBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("arrow-traced") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("computeNewLineBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("resetLineBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("equivalentLinesBar") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("equivalentLineSelect") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("tabCompareLinesBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("panelCompareLines") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("compareLinesList") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("compareLinesResults") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("Random deals for solve:") !=
              std::string::npos);
  ASSERT_TRUE(res_index->body.find("Random deals for test:") !=
              std::string::npos);
  ASSERT_TRUE(res_index->body.find("numTestIters") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("progressiveSolve") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("Progressive solve") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("openHelpBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("helpModal") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("helpTopicsNav") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("openFeedbackBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("feedbackModal") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("Send Bridge High Line Feedback") !=
              std::string::npos);
  ASSERT_TRUE(res_index->body.find(
                  "Report a bug, unexpected line of play, or suggestion for "
                  "Bridge High Line.") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("header-left") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("header-import-btn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("importHandModal") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("importIntroBox") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("initial cards/tricks") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("Hand record preferred") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("importSampleSheetBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("solve-iters-control") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("hand_15_261028") != std::string::npos);

  auto res_index_html = client.Get("/index.html");
  ASSERT_TRUE(res_index_html);
  ASSERT_EQ(res_index_html->status, 200);
  ASSERT_EQ(res_index_html->body.size(), web_assets::INDEX_HTML_VIEW.size());
  ASSERT_EQ(res_index_html->body, web_assets::INDEX_HTML_VIEW);

  auto res_help_html = client.Get("/help.html");
  ASSERT_TRUE(res_help_html);
  ASSERT_TRUE(res_help_html->status == 200);
  ASSERT_EQ(res_help_html->body.size(), web_assets::HELP_HTML_VIEW.size());
  ASSERT_EQ(res_help_html->body, web_assets::HELP_HTML_VIEW);
  ASSERT_TRUE(res_help_html->body.find("helpPageTopicsNav") != std::string::npos);
  ASSERT_NE(res_help_html->body.find("♠"), std::string::npos);
  ASSERT_TRUE(res_help_html->body.find(
              "Bridge High Line Solver — Help &amp; Strategy Guide") !=
          std::string::npos);
  ASSERT_TRUE(res_help_html->body.find(
              "https://github.com/mflaster/bridge-high-line/blob/main/docs/") !=
          std::string::npos);
  ASSERT_TRUE(res_help_html->body.find(
              "user-guide|bridge-strategy") != std::string::npos);
  ASSERT_TRUE(res_help_html->body.find("/^(#{1,6})\\s+(.*)$/") !=
          std::string::npos);
  ASSERT_TRUE(res_help_html->body.find("!/^#{1,6}\\s+/.test(lines[i])") !=
          std::string::npos);

  auto res_strategy = client.Get("/bridge-strategy.md");
  ASSERT_TRUE(res_strategy);
  ASSERT_TRUE(res_strategy->status == 200);
  ASSERT_EQ(res_strategy->body.size(),
            web_assets::BRIDGE_STRATEGY_MD_VIEW.size());
  ASSERT_EQ(res_strategy->body, web_assets::BRIDGE_STRATEGY_MD_VIEW);
  ASSERT_TRUE(res_strategy->body.find("How the Solver Thinks About Bridge") !=
          std::string::npos);
  ASSERT_NE(res_strategy->body.find("♠K"), std::string::npos);
  ASSERT_NE(res_strategy->body.find("♥A"), std::string::npos);
  ASSERT_NE(res_strategy->body.find("12–14 HCP"), std::string::npos);
  ASSERT_NE(res_strategy->body.find("—"), std::string::npos);

  auto res_guide = client.Get("/user-guide.md");
  ASSERT_TRUE(res_guide);
  ASSERT_TRUE(res_guide->status == 200);
  ASSERT_EQ(res_guide->body.size(), web_assets::USER_GUIDE_MD_VIEW.size());
  ASSERT_EQ(res_guide->body, web_assets::USER_GUIDE_MD_VIEW);
  ASSERT_TRUE(res_guide->body.find("Loading Hands & Setting Up a Deal") !=
          std::string::npos);
  ASSERT_NE(res_guide->body.find("📥 Import Hand"), std::string::npos);
  ASSERT_NE(res_guide->body.find("⌘V"), std::string::npos);
  ASSERT_NE(res_guide->body.find("—"), std::string::npos);
  ASSERT_TRUE(res_guide->body.find("images/hand-record-scanner.png") !=
          std::string::npos);
  ASSERT_TRUE(res_guide->body.find("images/decision-tree-inspector.png") !=
          std::string::npos);
  ASSERT_TRUE(res_guide->body.find("images/propose-and-compare-lines.png") !=
          std::string::npos);
  ASSERT_TRUE(res_guide->body.find("images/distribution-summary.png") !=
          std::string::npos);

  const std::pair<const char *, std::string_view> kExpectedDocImages[] = {
      {"/images/hand-record-scanner.png",
       web_assets::DOC_IMG_HAND_RECORD_SCANNER_PNG_VIEW},
      {"/images/decision-tree-inspector.png",
       web_assets::DOC_IMG_DECISION_TREE_INSPECTOR_PNG_VIEW},
      {"/images/propose-and-compare-lines.png",
       web_assets::DOC_IMG_PROPOSE_AND_COMPARE_LINES_PNG_VIEW},
      {"/images/distribution-summary.png",
       web_assets::DOC_IMG_DISTRIBUTION_SUMMARY_PNG_VIEW},
  };
  const std::string kPngMagic("\x89PNG\r\n\x1a\n", 8);
  for (const auto &[route, expected_bytes] : kExpectedDocImages) {
    auto res_img = client.Get(route);
    ASSERT_TRUE(res_img) << "Failed to GET " << route;
    ASSERT_EQ(res_img->status, 200) << "Unexpected status for " << route;
    ASSERT_EQ(res_img->get_header_value("Content-Type"), "image/png")
        << "Unexpected Content-Type for " << route;
    ASSERT_GT(res_img->body.size(), kPngMagic.size());
    ASSERT_EQ(res_img->body.substr(0, kPngMagic.size()), kPngMagic)
        << "Invalid PNG header for " << route;
    ASSERT_EQ(res_img->body.size(), expected_bytes.size())
        << "Truncated or mismatched byte length for " << route;
    ASSERT_EQ(res_img->body, expected_bytes)
        << "Body mismatch for " << route;
  }

  // Test CSS serving
  auto res_css = client.Get("/styles.css");
  ASSERT_TRUE(res_css);
  ASSERT_TRUE(res_css->status == 200);
  ASSERT_EQ(res_css->body.size(), web_assets::STYLES_CSS_VIEW.size());
  ASSERT_EQ(res_css->body, web_assets::STYLES_CSS_VIEW);
  ASSERT_TRUE(res_css->body.find(".traced-branch-node") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".traced-branch-link") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".trick-columns-header") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".card-chip.card-lead") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".card-chip.card-winner") != std::string::npos);
  ASSERT_TRUE(res_css->body.find("border-radius: 9999px") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".card-rank-playable") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".card-rank-current.card-rank-playable") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".equivalent-lines-bar") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".compare-line-row") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".compare-stacked-bar") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".feedback-modal-overlay") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".import-intro-box") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".solve-iters-input") != std::string::npos);
  ASSERT_TRUE(res_css->body.find(".solve-progressive-toggle") !=
              std::string::npos);
  ASSERT_TRUE(res_css->body.find(".help-markdown-body h4") !=
              std::string::npos);
  ASSERT_TRUE(res_css->body.find(".help-markdown-body h5") !=
              std::string::npos);
  ASSERT_TRUE(res_css->body.find(".help-markdown-body h6") !=
              std::string::npos);

  // Test JS serving across modular JS files
  auto res_js = client.Get("/app.js");
  ASSERT_TRUE(res_js);
  ASSERT_TRUE(res_js->status == 200);
  ASSERT_EQ(res_js->body.size(), web_assets::APP_JS_VIEW.size());
  ASSERT_EQ(res_js->body, web_assets::APP_JS_VIEW);
  ASSERT_NE(res_js->body.find(" — click card to trace #0 in Decision Tree"),
            std::string::npos);
  ASSERT_TRUE(res_js->body.find("function formatProposedCardsDescriptor") !=
              std::string::npos);
  ASSERT_TRUE(res_js->body.find("function openImportHandModal") !=
              std::string::npos);
  ASSERT_TRUE(res_js->body.find(
                  "document.getElementById('progressiveSolve')") !=
              std::string::npos);
  ASSERT_TRUE(res_js->body.find("bridge_high_line_deal_setup_panel_width") !=
              std::string::npos);
  ASSERT_TRUE(res_js->body.find("bridge_deal_setup_panel_width") !=
              std::string::npos);

  auto res_solver_api_js = client.Get("/solver_api.js");
  ASSERT_TRUE(res_solver_api_js);
  ASSERT_TRUE(res_solver_api_js->status == 200);
  ASSERT_EQ(res_solver_api_js->body.size(),
            web_assets::SOLVER_API_JS_VIEW.size());
  ASSERT_EQ(res_solver_api_js->body, web_assets::SOLVER_API_JS_VIEW);
  ASSERT_TRUE(res_solver_api_js->body.find("const WASM_NUM_THREADS =") !=
              std::string::npos);
  ASSERT_TRUE(res_solver_api_js->body.find(
                  "function ensureCrossOriginIsolation") != std::string::npos);
  ASSERT_TRUE(res_solver_api_js->body.find("bridge_high_line_coi_reloaded") !=
              std::string::npos);
  ASSERT_TRUE(res_solver_api_js->body.find("bridge_coi_reloaded") !=
              std::string::npos);

  auto res_deal_svg_js = client.Get("/deal_svg.js");
  ASSERT_TRUE(res_deal_svg_js);
  ASSERT_TRUE(res_deal_svg_js->status == 200);
  ASSERT_EQ(res_deal_svg_js->body.size(), web_assets::DEAL_SVG_JS_VIEW.size());
  ASSERT_EQ(res_deal_svg_js->body, web_assets::DEAL_SVG_JS_VIEW);
  ASSERT_TRUE(res_deal_svg_js->body.find("function handleProposeCardClick") !=
              std::string::npos);
  ASSERT_NE(res_deal_svg_js->body.find("♠"), std::string::npos);
  ASSERT_NE(res_deal_svg_js->body.find("♥"), std::string::npos);
  ASSERT_NE(res_deal_svg_js->body.find("♦"), std::string::npos);
  ASSERT_NE(res_deal_svg_js->body.find("♣"), std::string::npos);

  auto res_analysis_tabs_js = client.Get("/analysis_tabs.js");
  ASSERT_TRUE(res_analysis_tabs_js);
  ASSERT_TRUE(res_analysis_tabs_js->status == 200);
  ASSERT_EQ(res_analysis_tabs_js->body.size(),
            web_assets::ANALYSIS_TABS_JS_VIEW.size());
  ASSERT_EQ(res_analysis_tabs_js->body, web_assets::ANALYSIS_TABS_JS_VIEW);
  ASSERT_NE(res_analysis_tabs_js->body.find(
                "Top distinct lines of play — switch to inspect:"),
            std::string::npos);
  ASSERT_TRUE(res_analysis_tabs_js->body.find(
                  "function selectEquivalentLine") != std::string::npos);
  ASSERT_TRUE(res_analysis_tabs_js->body.find(
                  "function formatLineSuccessPctPrefix") != std::string::npos);
  ASSERT_TRUE(res_analysis_tabs_js->body.find(
                  "function buildSelectableLinesList") != std::string::npos);
  ASSERT_TRUE(res_analysis_tabs_js->body.find("Original line") !=
              std::string::npos);
  ASSERT_TRUE(res_analysis_tabs_js->body.find("Alt line") != std::string::npos);
  ASSERT_TRUE(res_analysis_tabs_js->body.find(
                  "function renderCompareLinesTab") != std::string::npos);
  ASSERT_TRUE(res_analysis_tabs_js->body.find(
                  "function renderComparePairSection") != std::string::npos);

  auto res_photo_scanner_js = client.Get("/photo_scanner.js");
  ASSERT_TRUE(res_photo_scanner_js);
  ASSERT_TRUE(res_photo_scanner_js->status == 200);
  ASSERT_EQ(res_photo_scanner_js->body.size(),
            web_assets::PHOTO_SCANNER_JS_VIEW.size());
  ASSERT_EQ(res_photo_scanner_js->body, web_assets::PHOTO_SCANNER_JS_VIEW);
  ASSERT_NE(res_photo_scanner_js->body.find("📋 Pick Board"), std::string::npos);
  ASSERT_NE(res_photo_scanner_js->body.find("…"), std::string::npos);

  auto res_decision_tree_js = client.Get("/decision_tree.js");
  ASSERT_TRUE(res_decision_tree_js);
  ASSERT_TRUE(res_decision_tree_js->status == 200);
  ASSERT_EQ(res_decision_tree_js->body.size(),
            web_assets::DECISION_TREE_JS_VIEW.size());
  ASSERT_EQ(res_decision_tree_js->body, web_assets::DECISION_TREE_JS_VIEW);
  ASSERT_TRUE(res_decision_tree_js->body.find("function traceHandByNumber") !=
              std::string::npos);
  ASSERT_TRUE(res_decision_tree_js->body.find("leadSeatIdx") !=
              std::string::npos);
  ASSERT_TRUE(res_decision_tree_js->body.find("trick-columns-header") !=
              std::string::npos);
  ASSERT_TRUE(res_decision_tree_js->body.find("function zoomAroundPoint") !=
              std::string::npos);
  ASSERT_TRUE(res_decision_tree_js->body.find(
                  "function getNodeFillProportions") != std::string::npos);
  ASSERT_TRUE(res_decision_tree_js->body.find("node-toggle-btn") !=
              std::string::npos);
  ASSERT_TRUE(res_decision_tree_js->body.find("function fitTreeTopAnchored") !=
              std::string::npos);
  ASSERT_TRUE(res_decision_tree_js->body.find("selectedTrickStates") !=
              std::string::npos);
  ASSERT_NE(res_decision_tree_js->body.find("<span class=\"card-suit-s\">♠</span>"),
            std::string::npos);
  ASSERT_NE(res_decision_tree_js->body.find("·"), std::string::npos);

  auto res_telemetry_js = client.Get("/telemetry_and_help.js");
  ASSERT_TRUE(res_telemetry_js);
  ASSERT_TRUE(res_telemetry_js->status == 200);
  ASSERT_EQ(res_telemetry_js->body.size(),
            web_assets::TELEMETRY_AND_HELP_JS_VIEW.size());
  ASSERT_EQ(res_telemetry_js->body, web_assets::TELEMETRY_AND_HELP_JS_VIEW);
  ASSERT_NE(res_telemetry_js->body.find("Help — Loading Hands & Deal Setup"),
            std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find(
                  "const APP_NAME = 'Bridge High Line';") != std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("__BRIDGE_HIGH_LINE_VERSION__") ==
              std::string::npos);
  ASSERT_TRUE(std::regex_search(
      res_telemetry_js->body,
      std::regex("const RAW_APP_VERSION = '([0-9a-f]{7,40}|dev)'\\.trim\\(\\);")));
  ASSERT_TRUE(res_telemetry_js->body.find(
                  "const APP_RELEASE = `bridge-high-line@${APP_VERSION}`;") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("function submitSentryFeedback") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find(
                  "https://github.com/mflaster/bridge-high-line/blob/main/docs/") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("user-guide|bridge-strategy") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("/^(#{1,6})\\s+(.*)$/") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("!/^#{1,6}\\s+/.test(lines[i])") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("SENTRY_FEEDBACK_TUNNEL_URL") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("function sendFeedbackViaTunnel") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("credentials: 'omit'") !=
              std::string::npos);
  ASSERT_TRUE(
      res_telemetry_js->body.find(
          "const feedbackMessage = (message || '').slice(0, 4096);") !=
      std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find(
                  "function getActivePresetAndHandInfo") != std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("Preset / Hand:") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("[Bridge High Line Error Report]") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("[Status Error Report]") ==
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("Release: ${APP_RELEASE}") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find(
                  "Thank you! Your Bridge High Line feedback has been "
                  "recorded.") != std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("release: APP_RELEASE") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("app_name: APP_NAME") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("app_version: APP_VERSION") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("bridge_high_line_anon_user_id") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("bridge_anon_user_id") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("bridge_high_line_feedback_name") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("bridge_feedback_name") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("bridge_high_line_feedback_email") !=
              std::string::npos);
  ASSERT_TRUE(res_telemetry_js->body.find("bridge_feedback_email") !=
              std::string::npos);

  ASSERT_TRUE(res_index->body.find("saveAnalysisBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("pdf_export.js") != std::string::npos);

  auto res_pdf_export_js = client.Get("/pdf_export.js");
  ASSERT_TRUE(res_pdf_export_js);
  ASSERT_TRUE(res_pdf_export_js->status == 200);
  ASSERT_EQ(res_pdf_export_js->body.size(),
            web_assets::PDF_EXPORT_JS_VIEW.size());
  ASSERT_EQ(res_pdf_export_js->body, web_assets::PDF_EXPORT_JS_VIEW);
  ASSERT_NE(res_pdf_export_js->body.find("S: '♠'"), std::string::npos);
  ASSERT_NE(res_pdf_export_js->body.find("H: '♥'"), std::string::npos);
  ASSERT_TRUE(res_pdf_export_js->body.find(
                  "function generateAnalysisPdfPages") != std::string::npos);
  ASSERT_TRUE(res_pdf_export_js->body.find(
                  "function buildPdfFromPageCanvases") != std::string::npos);
  ASSERT_TRUE(res_pdf_export_js->body.find("function saveAnalysisAsPdf") !=
              std::string::npos);

  // Test Presets Endpoints
  auto res_presets_file = client.Get("/presets.json");
  ASSERT_TRUE(res_presets_file);
  ASSERT_TRUE(res_presets_file->status == 200);
  ASSERT_EQ(res_presets_file->body.size(),
            web_assets::PRESETS_JSON_VIEW.size());
  ASSERT_EQ(res_presets_file->body, web_assets::PRESETS_JSON_VIEW);
  nlohmann::json presets_file_json = nlohmann::json::parse(res_presets_file->body);
  ASSERT_TRUE(presets_file_json.contains("finesse"));
  ASSERT_TRUE(presets_file_json.contains("nine_card_hearts"));
  ASSERT_TRUE(presets_file_json.contains("safety_play"));
  ASSERT_TRUE(presets_file_json.contains("twelve_card_spades"));
  ASSERT_TRUE(presets_file_json.contains("restricted_choice"));
  ASSERT_TRUE(presets_file_json.contains("mollo_6s"));
  ASSERT_TRUE(presets_file_json["mollo_6s"]["cur_trick"] == nlohmann::json::array({"DQ"}));
  ASSERT_TRUE(presets_file_json.contains("two_way_finesse"));
  ASSERT_TRUE(presets_file_json.contains("hand_8_261014"));
  ASSERT_TRUE(presets_file_json["hand_8_261014"]["cur_trick"] ==
          nlohmann::json::array({"CJ"}));
  ASSERT_TRUE(presets_file_json.contains("hand_6_261014"));
  const auto &h6 = presets_file_json["hand_6_261014"];
  ASSERT_TRUE(h6["cur_trick"] == nlohmann::json::array({"HA"}));
  ASSERT_TRUE(h6.contains("requirements"));
  ASSERT_TRUE(h6["requirements"]["E"]["would_bid"][0]["bid"] == "X");
  ASSERT_TRUE(h6["requirements"]["E"]["would_bid"][0]["after"] == "P 1S");
  ASSERT_TRUE(h6["requirements"]["W"]["would_bid"][0]["bid"] == "P");
  ASSERT_TRUE(presets_file_json.contains("hand_15_261028"));
  const auto &h15 = presets_file_json["hand_15_261028"];
  ASSERT_TRUE(h15["trump"] == "HEARTS");
  ASSERT_TRUE(h15["leader"] == "EAST");
  ASSERT_TRUE(h15["cur_trick"] == nlohmann::json::array({"S2"}));
  ASSERT_TRUE(h15["target"] == 10);
  ASSERT_TRUE(h15.contains("actual_deal"));
  for (const auto& [key, preset] : presets_file_json.items()) {
    ASSERT_TRUE(preset["iters"].get<int>() >= 100);
  }

  auto res_presets_api = client.Get("/api/presets");
  ASSERT_TRUE(res_presets_api);
  ASSERT_TRUE(res_presets_api->status == 200);
  ASSERT_EQ(res_presets_api->body.size(),
            web_assets::PRESETS_JSON_VIEW.size());
  ASSERT_EQ(res_presets_api->body, web_assets::PRESETS_JSON_VIEW);
  nlohmann::json presets_api_json = nlohmann::json::parse(res_presets_api->body);
  ASSERT_TRUE(presets_api_json.contains("endplay"));
  ASSERT_TRUE(presets_api_json.contains("nine_card_hearts"));
  ASSERT_TRUE(presets_api_json.contains("safety_play"));
  ASSERT_TRUE(presets_api_json.contains("twelve_card_spades"));
  ASSERT_TRUE(presets_api_json.contains("restricted_choice"));
  ASSERT_TRUE(presets_api_json.contains("mollo_6s"));
  ASSERT_TRUE(presets_api_json.contains("two_way_finesse"));
  ASSERT_TRUE(presets_api_json.contains("hand_8_261014"));
  ASSERT_TRUE(presets_api_json.contains("hand_6_261014"));
  ASSERT_TRUE(presets_api_json.contains("hand_15_261028"));
  for (const auto& [key, preset] : presets_api_json.items()) {
    ASSERT_TRUE(preset["iters"].get<int>() >= 100);
  }

  // Test Health Endpoint
  auto res_health = client.Get("/api/health");
  ASSERT_TRUE(res_health);
  ASSERT_TRUE(res_health->status == 200);
  nlohmann::json health_json = nlohmann::json::parse(res_health->body);
  ASSERT_TRUE(health_json["status"] == "ok");

  // Test Solve Status Endpoint
  LineFinder::SetSolveStatus("Analyzing trick 1...");
  auto res_status = client.Get("/api/solve_status");
  ASSERT_TRUE(res_status);
  ASSERT_TRUE(res_status->status == 200);
  nlohmann::json status_json = nlohmann::json::parse(res_status->body);
  ASSERT_TRUE(status_json["status"] == "Analyzing trick 1...");
  // The progress estimate only exists while a play-tree search is running.
  ASSERT_TRUE(!status_json.contains("progress"));
  ASSERT_TRUE(LineFinder::GetSolveProgress() < 0.0);

  server.Stop();
}

TEST(ServerTest, WebServerRESTAPIApiSolveIntegration) {
  int port = PickFreePort();
  WebServer server("127.0.0.1", port);
  ASSERT_TRUE(server.Start(/*async=*/true));

  std::this_thread::sleep_for(std::chrono::milliseconds(150));

  httplib::Client client("127.0.0.1", port);
  client.set_keep_alive(false);
  client.set_read_timeout(60, 0);

  // Test 1: Simple 2-Card Deal Finesse
  nlohmann::json solve_req;
  solve_req["hands"]["N"] = "S AQ; H -; D -; C -;";
  solve_req["hands"]["E"] = "S 54; H -; D -; C -;";
  solve_req["hands"]["S"] = "S 87; H -; D -; C -;";
  solve_req["hands"]["W"] = "S KJ; H -; D -; C -;";
  solve_req["trump"] = "SPADES";
  solve_req["leader"] = "NORTH";
  solve_req["min_tricks"] = 1;
  solve_req["num_iters"] = 1;

  auto res_solve = client.Post("/api/solve", solve_req.dump(), "application/json");
  ASSERT_TRUE(res_solve);
  ASSERT_TRUE(res_solve->status == 200);

  nlohmann::json res_json = nlohmann::json::parse(res_solve->body);
  ASSERT_TRUE(res_json["success"] == true);
  ASSERT_TRUE(res_json["tricks_won"] == 1);
  ASSERT_TRUE(res_json["best_lead"] == "SA");
  ASSERT_TRUE(res_json.contains("tree"));
  ASSERT_TRUE(res_json["tree"].contains("id"));
  ASSERT_TRUE(res_json.contains("solve_ms"));
  ASSERT_TRUE(res_json.contains("invariant_ms"));
  ASSERT_TRUE(res_json["solve_ms"].get<double>() >= 0.0);
  ASSERT_TRUE(res_json["invariant_ms"].get<double>() >= 0.0);

  // Test 2: 4-Card Endplay Deal Multi-Trick Tree Verification
  nlohmann::json endplay_req;
  endplay_req["hands"]["N"] = "S AK; H K2; D -; C -;";
  endplay_req["hands"]["E"] = "S 54; H QJ; D -; C -;";
  endplay_req["hands"]["S"] = "S QJ; H A3; D -; C -;";
  endplay_req["hands"]["W"] = "S 87; H T9; D -; C -;";
  endplay_req["trump"] = "HEARTS";
  endplay_req["leader"] = "NORTH";
  endplay_req["min_tricks"] = 3;

  auto res_endplay = client.Post("/api/solve", endplay_req.dump(), "application/json");
  ASSERT_TRUE(res_endplay);
  ASSERT_TRUE(res_endplay->status == 200);

  nlohmann::json endplay_json = nlohmann::json::parse(res_endplay->body);
  ASSERT_TRUE(endplay_json["success"] == true);
  ASSERT_TRUE(endplay_json["tricks_won"] == 4);

  // Check decision tree hierarchy down to 4 tricks
  auto &tree = endplay_json["tree"];
  std::string ep_root_label = tree["label"].get<std::string>();
  auto &trick1_node = (ep_root_label.find("#1:") != std::string::npos) ? tree : tree["children"][0];

  // Trick 1 (collapsed by default)
  ASSERT_TRUE(trick1_node["label"].get<std::string>().find("#1:") != std::string::npos);
  ASSERT_TRUE(trick1_node["collapsed"] == true);
  ASSERT_TRUE(trick1_node["children"].size() >= 1);

  // Trick 2
  auto &trick2_node = trick1_node["children"][0];
  ASSERT_TRUE(trick2_node["label"].get<std::string>().find("#2:") != std::string::npos);
  ASSERT_TRUE(trick2_node["children"].size() >= 1);

  // Trick 3
  auto &trick3_node = trick2_node["children"][0];
  ASSERT_TRUE(trick3_node["label"].get<std::string>().find("#3:") != std::string::npos);
  ASSERT_TRUE(trick3_node["children"].size() >= 1);

  // Trick 4
  auto &trick4_node = trick3_node["children"][0];
  ASSERT_TRUE(trick4_node["label"].get<std::string>().find("#4:") != std::string::npos);
  ASSERT_TRUE(trick4_node["type"] == "outcome");

  // Test 3: Invalid JSON payload handling
  auto res_bad = client.Post("/api/solve", "{invalid json}", "application/json");
  ASSERT_TRUE(res_bad);
  ASSERT_TRUE(res_bad->status == 400);

  // Test 4: Fuzzy solve returning distribution summary
  nlohmann::json fuzzy_req;
  fuzzy_req["hands"]["N"] = "S AQ";
  fuzzy_req["hands"]["E"] = "";
  fuzzy_req["hands"]["S"] = "S 32";
  fuzzy_req["hands"]["W"] = "";
  fuzzy_req["trump"] = "SPADES";
  fuzzy_req["leader"] = "NORTH";
  fuzzy_req["min_tricks"] = 1;
  fuzzy_req["num_iters"] = 1;

  auto res_fuzzy = client.Post("/api/solve", fuzzy_req.dump(), "application/json");
  ASSERT_TRUE(res_fuzzy);
  ASSERT_TRUE(res_fuzzy->status == 200);

  nlohmann::json fuzzy_json = nlohmann::json::parse(res_fuzzy->body);
  ASSERT_TRUE(fuzzy_json["success"] == true);
  ASSERT_TRUE(fuzzy_json.contains("solve_ms"));
  ASSERT_TRUE(fuzzy_json.contains("invariant_ms"));
  ASSERT_TRUE(fuzzy_json["solve_ms"].get<double>() >= 0.0);
  ASSERT_TRUE(fuzzy_json["invariant_ms"].get<double>() >= 0.0);
  ASSERT_TRUE(fuzzy_json.contains("distribution_summary"));
  auto &dist_sum = fuzzy_json["distribution_summary"];
  ASSERT_TRUE(dist_sum.contains("invariant_rules"));
  ASSERT_TRUE(dist_sum.contains("suit_bounds"));
  ASSERT_TRUE(dist_sum.contains("honor_stats"));

  // Test 5: Simple Finesse (Spades) fuzzy solve with leader SOUTH and unknown_cards S Kxxx
  nlohmann::json finesse_req;
  finesse_req["hands"]["N"] = "S AQ; H -; D -; C -;";
  finesse_req["hands"]["E"] = "";
  finesse_req["hands"]["S"] = "S 87; H -; D -; C -;";
  finesse_req["hands"]["W"] = "";
  finesse_req["trump"] = "SPADES";
  finesse_req["leader"] = "SOUTH";
  finesse_req["min_tricks"] = 2;
  finesse_req["num_iters"] = 25;
  finesse_req["unknown_cards"] = "S Kxxx";

  auto res_finesse = client.Post("/api/solve", finesse_req.dump(), "application/json");
  ASSERT_TRUE(res_finesse);
  ASSERT_TRUE(res_finesse->status == 200);
  nlohmann::json finesse_json = nlohmann::json::parse(res_finesse->body);
  ASSERT_TRUE(finesse_json["success"] == true);
  ASSERT_TRUE(finesse_json.contains("tree"));
  ASSERT_TRUE(finesse_json.contains("sample_hands"));
  ASSERT_TRUE(finesse_json["sample_hands"].is_array());
  ASSERT_TRUE(!finesse_json["sample_hands"].empty());
  ASSERT_TRUE(finesse_json["sample_hands"].size() <= 100);
  ASSERT_TRUE(finesse_json["sample_hands"][0].contains("N"));
  ASSERT_TRUE(finesse_json["sample_hands"][0].contains("E"));
  ASSERT_TRUE(finesse_json["sample_hands"][0].contains("S"));
  ASSERT_TRUE(finesse_json["sample_hands"][0].contains("W"));
  ASSERT_TRUE(finesse_json.contains("failure_sample_hands"));
  ASSERT_TRUE(finesse_json["failure_sample_hands"].is_array());
  ASSERT_TRUE(finesse_json.contains("all_hands"));
  ASSERT_TRUE(finesse_json["all_hands"].is_array());
  ASSERT_TRUE(static_cast<int>(finesse_json["all_hands"].size()) ==
          finesse_json["total_boards"].get<int>());
  for (int b = 0; b < finesse_json["total_boards"].get<int>(); ++b) {
    ASSERT_TRUE(finesse_json["all_hands"][b]["board_id"] == b);
    ASSERT_TRUE(finesse_json["all_hands"][b].contains("E"));
    ASSERT_TRUE(finesse_json["all_hands"][b].contains("W"));
    ASSERT_TRUE(finesse_json["all_hands"][b].contains("succeeded"));
  }
  std::set<int> leaf_boards;
  std::function<void(const nlohmann::json &)> collect_leaf_boards =
      [&](const nlohmann::json &n) {
    if (!n.contains("children") || n["children"].empty()) {
      ASSERT_TRUE(n.contains("boards"));
      for (const auto &b : n["boards"]) {
        leaf_boards.insert(b.get<int>());
      }
      return;
    }
    for (const auto &c : n["children"]) {
      collect_leaf_boards(c);
    }
  };
  collect_leaf_boards(finesse_json["tree"]);
  ASSERT_TRUE(static_cast<int>(leaf_boards.size()) ==
          finesse_json["total_boards"].get<int>());
  ASSERT_TRUE(!finesse_json.contains("failure_tree"));
  // Failed boards are attached to the single tree as failure leaves; together
  // they account for every failed board exactly once.
  std::function<int(const nlohmann::json &)> count_failure_leaf_boards =
      [&](const nlohmann::json &n) -> int {
    int sum = 0;
    if (n.value("failure", false)) {
      EXPECT_TRUE(n["type"] == "outcome");
      EXPECT_TRUE(n["label"].get<std::string>().rfind("Hand Failed", 0) == 0);
      EXPECT_TRUE(n["children"].empty());
      sum += static_cast<int>(n["boards"].size());
    }
    if (n.contains("children")) {
      for (const auto &c : n["children"]) {
        sum += count_failure_leaf_boards(c);
      }
    }
    return sum;
  };
  if (finesse_json["failure_boards"].get<int>() > 0) {
    ASSERT_TRUE(!finesse_json["failure_sample_hands"].empty());
    ASSERT_TRUE(count_failure_leaf_boards(finesse_json["tree"]) ==
            finesse_json["failure_boards"].get<int>());
    ASSERT_TRUE(finesse_json["tree"]["failure_boards"].get<int>() ==
            finesse_json["failure_boards"].get<int>());
  } else {
    ASSERT_TRUE(count_failure_leaf_boards(finesse_json["tree"]) == 0);
  }
  auto &finesse_tree = finesse_json["tree"];
  ASSERT_TRUE(finesse_tree.contains("label"));
  // Ensure the tree is collapsed and does not contain redundant 'Hand Succeeded' or 'after ...' single-child wrappers
  std::string root_label = finesse_tree["label"].get<std::string>();
  ASSERT_TRUE(root_label.find("Hand Succeeded") == std::string::npos);
  if (finesse_tree.contains("children") && !finesse_tree["children"].empty()) {
    for (const auto &c : finesse_tree["children"]) {
      std::string child_label = c["label"].get<std::string>();
      ASSERT_TRUE(child_label.find("Hand Succeeded") == std::string::npos);
    }
  }

  // Test 5b: 9-Card Hearts Deal solve (default 16 threads and explicit thread counts)
  nlohmann::json hearts9_req;
  hearts9_req["hands"]["N"] = "S 532; H T7; D T32; C 6;";
  hearts9_req["hands"]["E"] = "";
  hearts9_req["hands"]["S"] = "S K9; H -; D A854; C AKJ;";
  hearts9_req["hands"]["W"] = "";
  hearts9_req["trump"] = "HEARTS";
  hearts9_req["leader"] = "NORTH";
  hearts9_req["min_tricks"] = 6;
  hearts9_req["num_iters"] = 10;
  hearts9_req["unknown_cards"] = "S AJTQ64 D KQJ976 C T43Q98";

  auto res_hearts9 = client.Post("/api/solve", hearts9_req.dump(), "application/json");
  ASSERT_TRUE(res_hearts9);
  ASSERT_TRUE(res_hearts9->status == 200);
  nlohmann::json hearts9_json = nlohmann::json::parse(res_hearts9->body);
  ASSERT_TRUE(hearts9_json["success"] == true);
  ASSERT_TRUE(hearts9_json["num_threads"] == 16);

  for (int threads : {1, 2, 4, 8, 16}) {
    hearts9_req["num_threads"] = threads;
    hearts9_req["num_iters"] = 4;
    auto res_t = client.Post("/api/solve", hearts9_req.dump(), "application/json");
    ASSERT_TRUE(res_t);
    ASSERT_TRUE(res_t->status == 200);
    nlohmann::json t_json = nlohmann::json::parse(res_t->body);
    ASSERT_TRUE(t_json["success"] == true);
    ASSERT_TRUE(t_json["num_threads"] == threads);
  }

  // Test 6: Unknown cards with wildcard 'x' format (H Axxxx C xxxxx for 5-card ending)
  nlohmann::json wildcard_req;
  wildcard_req["hands"]["N"] = "H 43 C 432";
  wildcard_req["hands"]["E"] = "";
  wildcard_req["hands"]["S"] = "H 65 C 876";
  wildcard_req["hands"]["W"] = "";
  wildcard_req["trump"] = "HEARTS";
  wildcard_req["leader"] = "SOUTH";
  wildcard_req["min_tricks"] = 1;
  wildcard_req["num_iters"] = 5;
  wildcard_req["unknown_cards"] = "H Axxxx C xxxxx";

  auto res_wildcard = client.Post("/api/solve", wildcard_req.dump(), "application/json");
  ASSERT_TRUE(res_wildcard);
  ASSERT_TRUE(res_wildcard->status == 200);
  nlohmann::json wildcard_json = nlohmann::json::parse(res_wildcard->body);
  ASSERT_TRUE(wildcard_json["success"] == true);

  // Test 7: Error handling - conflicting unknown card
  nlohmann::json conflict_req;
  conflict_req["hands"]["N"] = "S AQ";
  conflict_req["hands"]["S"] = "S 87";
  conflict_req["unknown_cards"] = "S SAxx"; // SA already in North
  auto res_conflict = client.Post("/api/solve", conflict_req.dump(), "application/json");
  ASSERT_TRUE(res_conflict);
  ASSERT_TRUE(res_conflict->status == 400);
  nlohmann::json conflict_json = nlohmann::json::parse(res_conflict->body);
  ASSERT_TRUE(conflict_json["success"] == false);
  ASSERT_TRUE(conflict_json["error"].get<std::string>().find("conflicts") != std::string::npos);

  // Test 8: Error handling - invalid unknown card count (5 provided vs 4 expected)
  nlohmann::json count_err_req;
  count_err_req["hands"]["N"] = "S AQ";
  count_err_req["hands"]["S"] = "S 87";
  count_err_req["unknown_cards"] = "S Kxxxx"; // 5 cards provided, but 4 expected for 2-card ending
  auto res_count_err = client.Post("/api/solve", count_err_req.dump(), "application/json");
  ASSERT_TRUE(res_count_err);
  ASSERT_TRUE(res_count_err->status == 400);
  nlohmann::json count_err_json = nlohmann::json::parse(res_count_err->body);
  ASSERT_TRUE(count_err_json["success"] == false);
  ASSERT_TRUE(count_err_json["error"].get<std::string>().find("Invalid unknown cards count") != std::string::npos);

  // Test 9: 4-Card Endplay Preset Tree Structure & Depth
  nlohmann::json endplay_preset_req;
  endplay_preset_req["hands"]["N"] = "S AQT; H 2; D -; C -;";
  endplay_preset_req["hands"]["E"] = "";
  endplay_preset_req["hands"]["S"] = "S 876; H A; D -; C -;";
  endplay_preset_req["hands"]["W"] = "";
  endplay_preset_req["trump"] = "HEARTS";
  endplay_preset_req["leader"] = "SOUTH";
  endplay_preset_req["min_tricks"] = 3;
  endplay_preset_req["num_iters"] = 30;
  endplay_preset_req["unknown_cards"] = "S KJ9543 D 34";

  auto res_preset = client.Post("/api/solve", endplay_preset_req.dump(), "application/json");
  ASSERT_TRUE(res_preset);
  ASSERT_TRUE(res_preset->status == 200);
  nlohmann::json preset_json = nlohmann::json::parse(res_preset->body);
  ASSERT_TRUE(preset_json["success"] == true);
  ASSERT_TRUE(preset_json.contains("tree"));
  ASSERT_TRUE(preset_json.contains("num_lines"));
  ASSERT_TRUE(preset_json["num_lines"].get<int>() >= 1);
  ASSERT_TRUE(preset_json.contains("lines"));
  ASSERT_TRUE(preset_json["lines"].is_array());
  ASSERT_TRUE(static_cast<int>(preset_json["lines"].size()) ==
          preset_json["num_lines"].get<int>());
  std::set<std::string> seen_line_labels;
  for (size_t i = 0; i < preset_json["lines"].size(); ++i) {
    const auto &line_obj = preset_json["lines"][i];
    ASSERT_TRUE(line_obj["index"].get<size_t>() == i);
    ASSERT_TRUE(line_obj.contains("label"));
    std::string lbl = line_obj["label"].get<std::string>();
    ASSERT_TRUE(!lbl.empty());
    seen_line_labels.insert(lbl);
    ASSERT_TRUE(line_obj.contains("best_lead"));
    ASSERT_TRUE(!line_obj["best_lead"].get<std::string>().empty());
    ASSERT_TRUE(line_obj.contains("covered_boards"));
    if (i == 0) {
      ASSERT_TRUE(line_obj["covered_boards"] == preset_json["covered_boards"]);
    } else {
      ASSERT_TRUE(line_obj["covered_boards"].get<int>() <=
                  preset_json["lines"][i - 1]["covered_boards"].get<int>());
    }
    ASSERT_TRUE(line_obj.contains("covered_board_ids"));
    ASSERT_TRUE(line_obj["covered_board_ids"].is_array());
    ASSERT_TRUE(line_obj.contains("tree"));
    ASSERT_TRUE(line_obj["tree"].contains("id"));
  }
  ASSERT_TRUE(seen_line_labels.size() == preset_json["lines"].size());

  auto &ptree = preset_json["tree"];
  // Trick nodes may be wrapped in a "variants" condition node when several
  // generalized tricks share a branch; descend through those to the next
  // labelled trick.
  auto find_trick = [](nlohmann::json &start, const std::string &tag)
      -> nlohmann::json & {
    nlohmann::json *cur = &start;
    while (cur->contains("label") &&
           (*cur)["label"].get<std::string>().find(tag) == std::string::npos &&
           cur->contains("children") && !(*cur)["children"].empty()) {
      cur = &((*cur)["children"][0]);
    }
    return *cur;
  };
  auto &p_trick1 = find_trick(ptree, "#1:");

  // Depth 1: Trick 1
  ASSERT_TRUE(p_trick1["label"].get<std::string>().find("#1:") != std::string::npos);
  ASSERT_TRUE(p_trick1["children"].size() >= 1);

  // Depth 2: Trick 2
  auto &p_trick2 = find_trick(p_trick1["children"][0], "#2:");
  ASSERT_TRUE(p_trick2["label"].get<std::string>().find("#2:") != std::string::npos);
  ASSERT_TRUE(p_trick2["children"].size() >= 1);

  // Depth 3: Trick 3
  auto &p_trick3 = find_trick(p_trick2["children"][0], "#3:");
  ASSERT_TRUE(p_trick3["label"].get<std::string>().find("#3:") != std::string::npos);
  if (p_trick3["children"].size() > 1) {
    bool found_branch_cond = false;
    for (const auto &c : p_trick3["children"]) {
      if (c.contains("condition") && !c["condition"].get<std::string>().empty()) {
        found_branch_cond = true;
        std::string cond = c["condition"].get<std::string>();
        ASSERT_TRUE(cond.find("0 wins") == std::string::npos);
        ASSERT_TRUE(cond.find("1 wins") == std::string::npos);
        ASSERT_TRUE((cond.find("N wins") != std::string::npos || cond.find("E wins") != std::string::npos ||
                 cond.find("S wins") != std::string::npos || cond.find("W wins") != std::string::npos));
        ASSERT_TRUE(cond.find(" wins the ") != std::string::npos);
      }
    }
    ASSERT_TRUE(found_branch_cond);
  }

  // Depth 4: Trick 4 and outcome leaf
  auto &p_trick4 = find_trick(p_trick3["children"][0], "#4:");
  ASSERT_TRUE(p_trick4["label"].get<std::string>().find("#4:") !=
              std::string::npos);
  nlohmann::json *curr = &p_trick4;
  while (curr->contains("children") && !(*curr)["children"].empty()) {
    curr = &((*curr)["children"][0]);
  }
  ASSERT_TRUE((*curr)["type"] == "outcome");
  ASSERT_TRUE((*curr)["success_boards"] > 0);
  ASSERT_TRUE((*curr).contains("ns_tricks"));
  std::string leaf_lbl = (*curr)["label"].get<std::string>();
  ASSERT_TRUE(leaf_lbl.find("#4:") != std::string::npos ||
              leaf_lbl.find("Hand Succeeded") != std::string::npos);

  server.Stop();
}

TEST(ServerTest, BuildTreeFromConditionalLineCommonLeadCardLabel) {
  std::set<int> boards = {0, 1, 2};
  ConditionalLine root_line;

  ConditionalLine child1;
  child1.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("H2", "H7", boards),
      GeneralizedDemiStruct("H9", "HK", boards),
      boards, 0));

  ConditionalLine child2;
  child2.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("H3", "H7", boards),
      GeneralizedDemiStruct("HJ", "HQ", boards),
      boards, 0));

  root_line.AddCondition(new WinnerPlayCondition(0), child1);
  root_line.AddCondition(new WinnerPlayCondition(1), child2);

  int node_id = 0;
  auto node = BuildTreeFromConditionalLine(root_line, node_id);
  ASSERT_TRUE(node != nullptr);
  ASSERT_TRUE(node->label == "H7 is led");

  // Test fallback when declarer children have different lead cards (e.g.
  // IsCardGoodCondition in squeeze deals)
  ConditionalLine root_diff;
  ConditionalLine child_diff_1;
  child_diff_1.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("__", "HK", boards),
      GeneralizedDemiStruct("__", "S3", boards),
      boards, 2));

  ConditionalLine child_diff_2;
  child_diff_2.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("S_", "S2", boards),
      GeneralizedDemiStruct("__", "SA", boards),
      boards, 2));

  CardType hk = Card::ParseStringCard("HK");
  root_diff.AddCondition(new IsCardGoodCondition(hk, true), child_diff_1);
  root_diff.AddCondition(new IsCardGoodCondition(hk, false), child_diff_2);

  int node_id2 = 0;
  auto node_diff = BuildTreeFromConditionalLine(root_diff, node_id2);
  ASSERT_TRUE(node_diff != nullptr);
  ASSERT_EQ(node_diff->label, "Declarer leads");

  // Test state condition (e.g. PlayerDiscardedCondition) where both branches
  // happen to lead the same card (CJ): must still use "Declarer leads" rather
  // than "CJ is led".
  ConditionalLine root_state_same_lead;
  ConditionalLine child_state_1;
  child_state_1.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("C_", "CJ", boards),
      GeneralizedDemiStruct("C_", "CA", boards),
      boards, 0));
  ConditionalLine child_state_2;
  child_state_2.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("C_", "CJ", boards),
      GeneralizedDemiStruct("C_", "CQ", boards),
      boards, 0));
  root_state_same_lead.AddCondition(
      new PlayerDiscardedCondition(1, SPADES, true), child_state_1);
  root_state_same_lead.AddCondition(
      new PlayerDiscardedCondition(1, SPADES, false), child_state_2);

  int node_id_state = 0;
  auto node_state =
      BuildTreeFromConditionalLine(root_state_same_lead, node_id_state);
  ASSERT_TRUE(node_state != nullptr);
  ASSERT_EQ(node_state->label, "Declarer leads");

  // Test when a defender is on lead across branches
  ConditionalLine root_def;
  ConditionalLine child_def_1;
  child_def_1.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("H_", "H7", boards),
      GeneralizedDemiStruct("H_", "HK", boards),
      boards, 1));

  ConditionalLine child_def_2;
  child_def_2.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("S_", "SA", boards),
      GeneralizedDemiStruct("S_", "SK", boards),
      boards, 1));

  root_def.AddCondition(new TrickPlayCondition("(H_) H7 (H_) HK"), child_def_1);
  root_def.AddCondition(new TrickPlayCondition("(S_) SA (S_) SK"), child_def_2);

  int node_id3 = 0;
  auto node_def = BuildTreeFromConditionalLine(root_def, node_id3);
  ASSERT_TRUE(node_def != nullptr);
  ASSERT_EQ(node_def->label, "Defender leads");
}

TEST(ServerTest, FormatWinnerConditionAndFormatBranchConditionFormatting) {
  WinnerPlayCondition cond_no_cards(0);
  ASSERT_TRUE(FormatWinnerCondition(&cond_no_cards) == "North wins");
  ASSERT_TRUE(FormatBranchCondition(&cond_no_cards, false) == "if N wins");
  ASSERT_TRUE(FormatBranchCondition(&cond_no_cards, true) == "when N wins");

  WinnerPlayCondition cond_with_cards(1, std::vector<std::string>{"SK", "SQ"});
  ASSERT_TRUE(FormatWinnerCondition(&cond_with_cards) == "East wins the SK,SQ");
  ASSERT_TRUE(FormatBranchCondition(&cond_with_cards, false) == "if E wins the SK,SQ");
  ASSERT_TRUE(FormatBranchCondition(&cond_with_cards, true) == "when E wins the SK,SQ");
}

TEST(ServerTest, BuildTreeFromConditionalLinePreservesTrickLeaderAndWinner) {
  std::set<int> boards = {0, 1};
  ConditionalLine leaf_line(boards);

  // Trick 2: West (3) leads (S_), North plays S5, East plays (Sx), South wins SK
  ConditionalLine trick2_line;
  trick2_line.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("S_", "S5", boards),
      GeneralizedDemiStruct("Sx", "SK", boards),
      boards, /*ldr=*/3));
  trick2_line.AddCondition(new WinnerPlayCondition(2), leaf_line);

  // Trick 1: North (0) leads DT, East plays (Dx), South plays D8, West wins (DX)
  ConditionalLine trick1_line;
  trick1_line.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("Dx", "DT", boards),
      GeneralizedDemiStruct("DX", "D8", boards),
      boards, /*ldr=*/0));
  trick1_line.AddCondition(
      new WinnerPlayCondition(3, std::vector<std::string>{"DJ", "DQ", "DK"}),
      trick2_line);

  int node_id = 0;
  auto tree = BuildTreeFromConditionalLine(trick1_line, node_id);
  ASSERT_TRUE(tree != nullptr);
  ASSERT_TRUE(tree->leader == 0);
  ASSERT_TRUE(tree->winner == 3);
  ASSERT_TRUE(tree->children.size() == 1);

  auto trick2_node = tree->children[0];
  ASSERT_TRUE(trick2_node != nullptr);
  ASSERT_TRUE(trick2_node->leader == 3);
  ASSERT_TRUE(trick2_node->winner == 2);
  ASSERT_TRUE(trick2_node->branch_winner == 3);

  nlohmann::json j = *tree;
  ASSERT_TRUE(j["leader"] == 0);
  ASSERT_TRUE(j["winner"] == 3);
  ASSERT_TRUE(j["children"][0]["leader"] == 3);
  ASSERT_TRUE(j["children"][0]["winner"] == 2);
  ASSERT_TRUE(j["children"][0]["branch_winner"] == 3);
}

TEST(ServerTest, UnmatchedDefenderPlayAttachesToConditionNode) {
  // North (0) leads C6; South (2) holds CJ.
  // Variant 1: C6 (Cx) CJ (C_) -> when S wins (board 0)
  // Variant 2: C6 (CA) CJ (C_) -> when E wins (board 1)
  // Failed board 2: East plays C2 (matches Cx), West plays CQ (matches C_) and
  // wins -> winner failure ("if W wins the CQ"), must attach under Variant 1.
  // Failed board 3: East is void in clubs and discards D6 -> unmatched defender
  // discard ("if E discards"), must attach to "C6 is led" as a
  // sibling of Variant 1, NOT as a child of Variant 1.
  // Failed board 4: East is void in clubs and discards S7 -> consolidated into
  // the same "if E discards" sibling failure leaf with board 3.
  // Failed board 5: East follows suit with CK (neither Cx nor CA) -> unmatched
  // non-discard play ("if E plays CK").
  std::set<int> b0 = {0};
  std::set<int> b1 = {1};
  ConditionalLine leaf0(b0);
  ConditionalLine leaf1(b1);

  ConditionalLine var1;
  var1.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("Cx", "C6", b0),
      GeneralizedDemiStruct("C_", "CJ", b0), b0, /*ldr=*/0));
  var1.AddCondition(new WinnerPlayCondition(2), leaf0);

  ConditionalLine var2;
  var2.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("CA", "C6", b1),
      GeneralizedDemiStruct("C_", "CJ", b1), b1, /*ldr=*/0));
  var2.AddCondition(new WinnerPlayCondition(1), leaf1);

  ConditionalLine multi_root;
  multi_root.set_total_boards(6);
  multi_root.AddCondition(new TrickPlayCondition("C6 (Cx) CJ (C_)"), var1);
  multi_root.AddCondition(new TrickPlayCondition("C6 (CA) CJ (C_)"), var2);

  auto make_board = [](const std::string &n, const std::string &e,
                       const std::string &s, const std::string &w) {
    BoardState bs;
    bs.SetHands({ParseHand(n), ParseHand(e), ParseHand(s), ParseHand(w)});
    bs.SetTrump(NOTRUMP);
    bs.SetLead(NORTH);
    bs.MarkMissingCardsAsPlayed();
    return bs;
  };

  std::vector<BoardState> boards = {
      make_board("C6", "C2", "CJ", "C3"),  // board 0: S wins CJ
      make_board("C6", "CA", "CJ", "C3"),  // board 1: E wins CA
      make_board("C6", "C2", "CJ", "CQ"),  // board 2: W wins CQ (matches C_)
      make_board("C6", "D6", "CJ", "C3"),  // board 3: E discards D6
      make_board("C6", "S7", "CJ", "C3"),  // board 4: E discards S7
      make_board("C6", "CK", "CJ", "C3"),  // board 5: E plays CK (unmatched)
  };

  FailureIndex failures = IndexFailures(multi_root, boards, {2, 3, 4, 5}, 1);
  int node_id = 0;
  auto tree =
      BuildTreeFromConditionalLine(multi_root, node_id, 1, 6, 0, &failures);
  ASSERT_TRUE(tree != nullptr);
  ASSERT_TRUE(tree->type == "condition");
  ASSERT_TRUE(tree->label == "C6 is led");
  // 2 trick variants + 2 sibling failure leaves ("if E plays CK",
  // "if E discards")
  ASSERT_TRUE(tree->children.size() == 4);

  auto var1_node = tree->children[0];
  ASSERT_TRUE(var1_node->label == "#1: C6 (Cx) CJ (C_)");
  // Variant 1 has 1 success child + 1 winner-failure child ("if W wins the CQ")
  ASSERT_TRUE(var1_node->children.size() == 2);
  ASSERT_TRUE(var1_node->children[1]->failure == true);
  ASSERT_TRUE(var1_node->children[1]->condition == "if W wins the CQ");
  ASSERT_TRUE(var1_node->children[1]->board_to_trick.at("2") == "C6 C2 CJ CQ");

  auto ck_fail = tree->children[2];
  ASSERT_TRUE(ck_fail->failure == true);
  ASSERT_TRUE(ck_fail->condition == "if E plays CK");
  ASSERT_TRUE(ck_fail->trick == "C6 CK CJ C3");
  ASSERT_TRUE(ck_fail->leader == 0);
  ASSERT_TRUE(ck_fail->winner == 1);
  ASSERT_TRUE(ck_fail->failure_boards == 1);

  auto discard_fail = tree->children[3];
  ASSERT_TRUE(discard_fail->failure == true);
  ASSERT_TRUE(discard_fail->condition == "if E discards");
  ASSERT_TRUE(discard_fail->trick == "C6 (R_) CJ C3");
  ASSERT_TRUE(discard_fail->board_to_trick.at("3") == "C6 D6 CJ C3");
  ASSERT_TRUE(discard_fail->board_to_trick.at("4") == "C6 S7 CJ C3");
  ASSERT_TRUE(discard_fail->leader == 0);
  ASSERT_TRUE(discard_fail->winner == 2);
  ASSERT_TRUE(discard_fail->failure_boards == 2);

  // Also verify single-variant trick node wraps in "C6 is led" when an
  // unmatched defender play occurs.
  FailureIndex single_failures = IndexFailures(var1, boards, {3}, 1);
  int single_node_id = 0;
  auto single_tree = BuildTreeFromConditionalLine(var1, single_node_id, 1, 6, 0,
                                                  &single_failures);
  ASSERT_TRUE(single_tree != nullptr);
  ASSERT_TRUE(single_tree->type == "condition");
  ASSERT_TRUE(single_tree->label == "C6 is led");
  ASSERT_TRUE(single_tree->children.size() == 2);
  ASSERT_TRUE(single_tree->children[0]->label == "#1: C6 (Cx) CJ (C_)");
  ASSERT_TRUE(single_tree->children[0]->condition == "C6 (Cx) CJ (C_)");
  ASSERT_TRUE(single_tree->children[1]->failure == true);
  ASSERT_TRUE(single_tree->children[1]->condition == "if E discards");
  ASSERT_TRUE(single_tree->children[1]->trick == "C6 D6 CJ C3");
}

TEST(ServerTest, WebServerConcurrentMultithreadedApiSolveRequests) {
  int port = PickFreePort();
  WebServer server("127.0.0.1", port);
  ASSERT_TRUE(server.Start(/*async=*/true));

  std::this_thread::sleep_for(std::chrono::milliseconds(150));

  // Sequential baseline
  httplib::Client baseline_client("127.0.0.1", port);
  baseline_client.set_keep_alive(false);
  baseline_client.set_read_timeout(60, 0);

  nlohmann::json endplay_req;
  endplay_req["hands"]["N"] = "S AK; H K2; D -; C -;";
  endplay_req["hands"]["E"] = "S 54; H QJ; D -; C -;";
  endplay_req["hands"]["S"] = "S QJ; H A3; D -; C -;";
  endplay_req["hands"]["W"] = "S 87; H T9; D -; C -;";
  endplay_req["trump"] = "HEARTS";
  endplay_req["leader"] = "NORTH";
  endplay_req["min_tricks"] = 3;

  auto res_baseline = baseline_client.Post("/api/solve", endplay_req.dump(), "application/json");
  ASSERT_TRUE(res_baseline);
  ASSERT_TRUE(res_baseline->status == 200);

  nlohmann::json baseline_json = nlohmann::json::parse(res_baseline->body);
  ASSERT_TRUE(baseline_json["success"] == true);
  int baseline_tricks = baseline_json["tricks_won"];

  // Concurrent execution with multiple threads
  constexpr int num_threads = 8;
  constexpr int requests_per_thread = 5;
  std::vector<std::thread> threads;
  std::atomic<bool> all_passed{true};

  for (int t = 0; t < num_threads; ++t) {
    threads.emplace_back([port, &endplay_req, baseline_tricks, &all_passed]() {
      httplib::Client client("127.0.0.1", port);
      client.set_keep_alive(false);
      client.set_read_timeout(60, 0);

      for (int i = 0; i < requests_per_thread; ++i) {
        auto res = client.Post("/api/solve", endplay_req.dump(), "application/json");
        if (!res || res->status != 200) {
          all_passed = false;
          return;
        }
        nlohmann::json res_json = nlohmann::json::parse(res->body);
        if (res_json["success"] != true || res_json["tricks_won"] != baseline_tricks) {
          all_passed = false;
          return;
        }
      }
    });
  }

  for (auto &th : threads) {
    if (th.joinable()) {
      th.join();
    }
  }

  ASSERT_TRUE(all_passed.load());

  server.Stop();
}

TEST(ServerTest, WebServerSolveStatusLifecycleTest) {
  int port = 18086;
  WebServer server("127.0.0.1", port);
  ASSERT_TRUE(server.Start(/*async=*/true));
  std::this_thread::sleep_for(std::chrono::milliseconds(150));

  httplib::Client client("127.0.0.1", port);
  client.set_keep_alive(false);
  client.set_read_timeout(60, 0);

  nlohmann::json req;
  req["hands"]["N"] = "S AQ; H -; D -; C -;";
  req["hands"]["E"] = "";
  req["hands"]["S"] = "S 87; H -; D -; C -;";
  req["hands"]["W"] = "";
  req["trump"] = "SPADES";
  req["leader"] = "SOUTH";
  req["min_tricks"] = 2;
  req["num_iters"] = 10;
  req["unknown_cards"] = "S Kxxx";

  auto res = client.Post("/api/solve", req.dump(), "application/json");
  ASSERT_TRUE(res);
  ASSERT_TRUE(res->status == 200);

  auto res_status = client.Get("/api/solve_status");
  ASSERT_TRUE(res_status);
  ASSERT_TRUE(res_status->status == 200);
  nlohmann::json status_json = nlohmann::json::parse(res_status->body);
  ASSERT_TRUE(status_json["status"] == "Solve complete.");

  // Test mid-trick solve with cur_trick, start_trick_num, and initial_ns_tricks
  nlohmann::json mid_req;
  mid_req["hands"]["N"] = "S AQ; H -; D -; C -;";
  mid_req["hands"]["E"] = "";
  mid_req["hands"]["S"] = "S 87; H -; D -; C -;";
  mid_req["hands"]["W"] = "S 4; H -; D -; C -;";
  mid_req["trump"] = "SPADES";
  mid_req["leader"] = "SOUTH";
  mid_req["min_tricks"] = 1;
  mid_req["num_iters"] = 15;
  mid_req["unknown_cards"] = "S Kxx";
  mid_req["cur_trick"] = nlohmann::json::array({"S8", "S4"});
  mid_req["start_trick_num"] = 2;
  mid_req["initial_ns_tricks"] = 1;

  auto res_mid = client.Post("/api/solve", mid_req.dump(), "application/json");
  ASSERT_TRUE(res_mid);
  ASSERT_TRUE(res_mid->status == 200);
  nlohmann::json mid_json = nlohmann::json::parse(res_mid->body);
  ASSERT_TRUE(mid_json["success"] == true);
  ASSERT_TRUE(mid_json["best_lead"] == "S8");
  ASSERT_TRUE(mid_json["tricks_won"] == 2);
  ASSERT_TRUE(mid_json.contains("tree"));
  std::string root_lbl = mid_json["tree"].value("label", "");
  if (root_lbl.find("#") == std::string::npos &&
      mid_json["tree"].contains("children") &&
      !mid_json["tree"]["children"].empty()) {
    root_lbl = mid_json["tree"]["children"][0].value("label", "");
  }
  ASSERT_TRUE(root_lbl.find("#2:") != std::string::npos);

  // Test suit_max requirement (e.g. East showed out of Diamonds on a prior
  // trick, so East must have 0 Diamonds in all simulated hands).
  nlohmann::json void_req;
  void_req["hands"]["N"] = "S A; D A;";
  void_req["hands"]["E"] = "";
  void_req["hands"]["S"] = "S K; D K;";
  void_req["hands"]["W"] = "";
  void_req["trump"] = "NOTRUMP";
  void_req["leader"] = "NORTH";
  void_req["min_tricks"] = 2;
  void_req["num_iters"] = 20;
  void_req["unknown_cards"] = "S QJ D QJ";
  void_req["requirements"]["E"]["suit_max"]["D"] = 0;

  auto res_void = client.Post("/api/solve", void_req.dump(), "application/json");
  ASSERT_TRUE(res_void);
  ASSERT_TRUE(res_void->status == 200);
  nlohmann::json void_json = nlohmann::json::parse(res_void->body);
  ASSERT_TRUE(void_json["success"] == true);
  for (const auto &h : void_json["all_hands"]) {
    std::string e_hand = h["E"].get<std::string>();
    ASSERT_TRUE(e_hand.find("D ") == std::string::npos);
  }

  // Test reuse_deals + replay_tricks: a subsequent manual alternate line solve
  // operates on the exact same dealt hands (0..N-1) and returns top-level
  // covered_board_ids.
  nlohmann::json base_req;
  base_req["hands"]["N"] = "S AQ; H 2; D -; C -;";
  base_req["hands"]["E"] = "";
  base_req["hands"]["S"] = "S 87; H A; D -; C -;";
  base_req["hands"]["W"] = "";
  base_req["trump"] = "SPADES";
  base_req["leader"] = "SOUTH";
  base_req["min_tricks"] = 3;
  base_req["num_iters"] = 16;
  base_req["unknown_cards"] = "S K432 H 43";

  auto res_base = client.Post("/api/solve", base_req.dump(), "application/json");
  ASSERT_TRUE(res_base);
  ASSERT_TRUE(res_base->status == 200);
  nlohmann::json base_json = nlohmann::json::parse(res_base->body);
  ASSERT_TRUE(base_json["success"] == true);
  ASSERT_TRUE(base_json.contains("covered_board_ids"));
  ASSERT_TRUE(base_json["all_hands"].size() == 16);

  // Now compute an alternate line with reuse_deals=true after Trick 1 (HA H3 H2 H4)
  nlohmann::json alt_req;
  alt_req["hands"]["N"] = "S AQ; H -; D -; C -;";
  alt_req["hands"]["E"] = "";
  alt_req["hands"]["S"] = "S 87; H -; D -; C -;";
  alt_req["hands"]["W"] = "";
  alt_req["trump"] = "SPADES";
  alt_req["leader"] = "SOUTH";
  alt_req["min_tricks"] = 2;
  alt_req["num_iters"] = 16;
  alt_req["unknown_cards"] = "S K432";
  alt_req["start_trick_num"] = 2;
  alt_req["initial_ns_tricks"] = 1;
  alt_req["reuse_deals"] = true;
  alt_req["replay_tricks"] =
      nlohmann::json::array({nlohmann::json::array({"HA", "Hx", "H2", "Hx"})});

  auto res_alt = client.Post("/api/solve", alt_req.dump(), "application/json");
  ASSERT_TRUE(res_alt);
  ASSERT_TRUE(res_alt->status == 200);
  nlohmann::json alt_json = nlohmann::json::parse(res_alt->body);
  ASSERT_TRUE(alt_json["success"] == true);
  ASSERT_TRUE(alt_json.contains("covered_board_ids"));
  ASSERT_TRUE(alt_json["all_hands"].size() == 16);
  for (int i = 0; i < 16; ++i) {
    ASSERT_TRUE(alt_json["all_hands"][i]["E"] == base_json["all_hands"][i]["E"]);
    ASSERT_TRUE(alt_json["all_hands"][i]["W"] == base_json["all_hands"][i]["W"]);
  }

  // Regression test: alternate line with reuse_deals=true, replay_tricks where
  // some boards cannot follow the branch (!valid_for_branch), and initial-hand
  // requirements (e.g. HighCardRange / WouldBid / contradictory SuitLength on
  // remaining cards) does not crash in FuzzyBoardState::Randomize.
  nlohmann::json alt_reqs_req = alt_req;
  alt_reqs_req["replay_tricks"] =
      nlohmann::json::array({nlohmann::json::array({"HA", "H4", "H2", "H3"})});
  alt_reqs_req["requirements"]["W"]["hcp_low"] = 10;
  alt_reqs_req["requirements"]["W"]["hcp_high"] = 37;
  alt_reqs_req["requirements"]["W"]["would_bid"] =
      nlohmann::json::array({{{"bid", "1NT"}, {"after", ""}}});
  alt_reqs_req["requirements"]["E"]["suit_max"]["S"] = 0;

  auto res_alt_reqs =
      client.Post("/api/solve", alt_reqs_req.dump(), "application/json");
  ASSERT_TRUE(res_alt_reqs);
  ASSERT_TRUE(res_alt_reqs->status == 200);
  nlohmann::json alt_reqs_json = nlohmann::json::parse(res_alt_reqs->body);
  ASSERT_TRUE(alt_reqs_json["success"] == true);

  // Regression test: if a solve request triggers a glog LOG(FATAL) (e.g. an
  // invalid trump string passed to Card::ParseSuit), WebServer::SolveJson
  // intercepts the fatal log and returns a clean HTTP 400 JSON error with the
  // file/line/message instead of dumping core and killing the server.
  nlohmann::json fatal_req = base_req;
  fatal_req["trump"] = "INVALID_SUIT_STRING";
  auto res_fatal =
      client.Post("/api/solve", fatal_req.dump(), "application/json");
  ASSERT_TRUE(res_fatal);
  ASSERT_TRUE(res_fatal->status == 400);
  nlohmann::json fatal_json = nlohmann::json::parse(res_fatal->body);
  ASSERT_TRUE(fatal_json["success"] == false);
  std::string fatal_err = fatal_json.value("error", "");
  ASSERT_TRUE(fatal_err.find("Unknown suit string") != std::string::npos);

  // Test /api/stop_solve endpoint and subsequent solve recovery
  auto res_stop = client.Post("/api/stop_solve", "", "application/json");
  ASSERT_TRUE(res_stop);
  ASSERT_TRUE(res_stop->status == 200);
  nlohmann::json stop_json = nlohmann::json::parse(res_stop->body);
  ASSERT_TRUE(stop_json["status"] == "stopping");
  ASSERT_TRUE(LineFinder::IsStopRequested());

  // Next /api/solve clears the stop flag automatically and succeeds
  auto res_after_stop =
      client.Post("/api/solve", base_req.dump(), "application/json");
  ASSERT_TRUE(res_after_stop);
  ASSERT_TRUE(res_after_stop->status == 200);
  nlohmann::json after_stop_json = nlohmann::json::parse(res_after_stop->body);
  ASSERT_TRUE(after_stop_json["success"] == true);
  ASSERT_TRUE(!LineFinder::IsStopRequested());

  auto res_index = client.Get("/");
  ASSERT_TRUE(res_index);
  ASSERT_TRUE(res_index->body.find("stopSolveBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("stopSolveActionBtn") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("photoScanModal") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("declarerRotateBar") != std::string::npos);
  ASSERT_TRUE(res_index->body.find("pdfPageBar") != std::string::npos);
  ASSERT_TRUE(res_index->body.find(
              "image/*,.pdf,application/pdf,.pbn,.lin,.txt,.deal") !=
          std::string::npos);

  auto res_app_js = client.Get("/app.js");
  ASSERT_TRUE(res_app_js);
  ASSERT_TRUE(res_app_js->body.find("applyDeclarerRotation") !=
              std::string::npos);

  // Test partial-trick proposal with wildcard 'x' moved from Unknown Cards
  // into West's hand (e.g. Simple Finesse preset: S7, Sx, SA).
  auto res_fin_base = client.Post("/api/solve", req.dump(), "application/json");
  ASSERT_TRUE(res_fin_base);
  ASSERT_TRUE(res_fin_base->status == 200);
  nlohmann::json fin_base_json = nlohmann::json::parse(res_fin_base->body);
  ASSERT_TRUE(fin_base_json["success"] == true);

  nlohmann::json fin_partial_req;
  fin_partial_req["hands"]["N"] = "S AQ; H -; D -; C -;";
  fin_partial_req["hands"]["E"] = "";
  fin_partial_req["hands"]["S"] = "S 87; H -; D -; C -;";
  fin_partial_req["hands"]["W"] = "S x; H -; D -; C -;";
  fin_partial_req["trump"] = "SPADES";
  fin_partial_req["leader"] = "SOUTH";
  fin_partial_req["min_tricks"] = 2;
  fin_partial_req["num_iters"] = 10;
  fin_partial_req["unknown_cards"] = "S Kxx";
  fin_partial_req["cur_trick"] = nlohmann::json::array({"S7", "Sx", "SA"});
  fin_partial_req["start_trick_num"] = 1;
  fin_partial_req["initial_ns_tricks"] = 0;
  fin_partial_req["reuse_deals"] = true;
  fin_partial_req["replay_tricks"] = nlohmann::json::array();

  auto res_fin_partial =
      client.Post("/api/solve", fin_partial_req.dump(), "application/json");
  ASSERT_TRUE(res_fin_partial);
  ASSERT_TRUE(res_fin_partial->status == 200);
  nlohmann::json fin_partial_json =
      nlohmann::json::parse(res_fin_partial->body);
  ASSERT_TRUE(fin_partial_json["success"] == true);
  ASSERT_TRUE(fin_partial_json["total_boards"] == 10);
  ASSERT_TRUE(fin_partial_json["success_boards"] == 0);
  ASSERT_TRUE(fin_partial_json["failure_boards"] == 10);
  ASSERT_TRUE(fin_partial_json.contains("tree"));
  ASSERT_TRUE(fin_partial_json["tree"]["label"].get<std::string>().find(
              "#1: S7 (S") != std::string::npos);
  ASSERT_TRUE(fin_partial_json["tree"]["label"].get<std::string>().find(
              ") SA (S") != std::string::npos);
  ASSERT_TRUE(fin_partial_json["tree"].contains("children"));
  ASSERT_TRUE(!fin_partial_json["tree"]["children"].empty());
  ASSERT_TRUE(fin_partial_json["tree"]["children"][0]["failure"] == true);
  for (int i = 0; i < 10; ++i) {
    ASSERT_TRUE(fin_partial_json["all_hands"][i]["E"] ==
            fin_base_json["all_hands"][i]["E"]);
    ASSERT_TRUE(fin_partial_json["all_hands"][i]["W"] ==
            fin_base_json["all_hands"][i]["W"]);
  }

  server.Stop();
}

TEST(ServerTest, WebServerDirectSolveJsonAndProgressCallback) {
  WebServer engine;
  std::vector<std::string> progress_statuses;
  LineFinder::SetProgressCallback(
      [&progress_statuses](const std::string &status, double) {
        progress_statuses.push_back(status);
      });

  nlohmann::json req;
  req["hands"]["N"] = "S AQ; H -; D -; C -;";
  req["hands"]["E"] = "S 54; H -; D -; C -;";
  req["hands"]["S"] = "S 87; H -; D -; C -;";
  req["hands"]["W"] = "S KJ; H -; D -; C -;";
  req["trump"] = "SPADES";
  req["leader"] = "NORTH";
  req["min_tricks"] = 1;
  req["num_iters"] = 1;
  req["num_threads"] = 1;

  int status_code = 0;
  std::string body = engine.SolveJson(req.dump(), &status_code);
  LineFinder::SetProgressCallback(nullptr);

  ASSERT_TRUE(status_code == 200);
  nlohmann::json res = nlohmann::json::parse(body);
  ASSERT_TRUE(res["success"] == true);
  ASSERT_TRUE(res["tricks_won"] == 1);
  ASSERT_TRUE(res["best_lead"] == "SA");
  ASSERT_TRUE(!progress_statuses.empty());

  nlohmann::json st = nlohmann::json::parse(engine.GetSolveStatusJson());
  ASSERT_TRUE(st["status"] == "Solve complete.");
}

TEST(ServerTest, WebServerSolveJsonActualDealEvaluationBoard0) {
  WebServer engine;

  // Simple finesse: North has S AQ, South has S 87, unknown S Kxx5.
  // South leads S7 to finesse SQ.
  // Case 1: Actual layout has SK onside in West -> should succeed (2 tricks).
  nlohmann::json req_make;
  req_make["hands"]["N"] = "S AQ; H -; D -; C -;";
  req_make["hands"]["E"] = "";
  req_make["hands"]["S"] = "S 87; H -; D -; C -;";
  req_make["hands"]["W"] = "";
  req_make["trump"] = "SPADES";
  req_make["leader"] = "SOUTH";
  req_make["min_tricks"] = 2;
  req_make["num_iters"] = 6;
  req_make["num_threads"] = 1;
  req_make["unknown_cards"] = "S Kxx5";
  req_make["actual_deal"]["N"] = "S AQ; H -; D -; C -;";
  req_make["actual_deal"]["E"] = "S x5; H -; D -; C -;";
  req_make["actual_deal"]["S"] = "S 87; H -; D -; C -;";
  req_make["actual_deal"]["W"] = "S Kx; H -; D -; C -;";

  int status_make = 0;
  std::string body_make = engine.SolveJson(req_make.dump(), &status_make);
  ASSERT_TRUE(status_make == 200);
  nlohmann::json res_make = nlohmann::json::parse(body_make);
  ASSERT_TRUE(res_make["success"] == true);
  ASSERT_TRUE(res_make["total_boards"] == 6);
  ASSERT_TRUE(res_make.contains("actual_hand"));
  ASSERT_TRUE(res_make["actual_hand"]["board_id"] == -1);
  ASSERT_TRUE(res_make["actual_hand"]["succeeded"] == true);
  ASSERT_TRUE(res_make["actual_hand"]["ns_tricks"] == 2);
  ASSERT_TRUE(res_make["tree"].contains("boards"));
  const auto &root_boards_make = res_make["tree"]["boards"];
  ASSERT_TRUE(std::find(root_boards_make.begin(), root_boards_make.end(), -1) !=
          root_boards_make.end());

  // Case 2: Actual layout has SK offside in East -> finesse fails (1 trick).
  nlohmann::json req_fail = req_make;
  req_fail["actual_deal"]["E"] = "S Kx; H -; D -; C -;";
  req_fail["actual_deal"]["W"] = "S x5; H -; D -; C -;";

  int status_fail = 0;
  std::string body_fail = engine.SolveJson(req_fail.dump(), &status_fail);
  ASSERT_TRUE(status_fail == 200);
  nlohmann::json res_fail = nlohmann::json::parse(body_fail);
  ASSERT_TRUE(res_fail["success"] == true);
  ASSERT_TRUE(res_fail["total_boards"] == 6);
  ASSERT_TRUE(res_fail.contains("actual_hand"));
  ASSERT_TRUE(res_fail["actual_hand"]["board_id"] == -1);
  ASSERT_TRUE(res_fail["actual_hand"]["succeeded"] == false);
  ASSERT_TRUE(res_fail["actual_hand"]["ns_tricks"] == 1);
  const auto &root_boards_fail = res_fail["tree"]["boards"];
  ASSERT_TRUE(std::find(root_boards_fail.begin(), root_boards_fail.end(), -1) !=
          root_boards_fail.end());
}

TEST(ServerTest, WebServerSolveJsonWouldBidRequirements) {
  WebServer engine;

  // Base E (11 cards): S 4; H QT; D KJT7; C T754 (6 HCP).
  // Base W (11 cards): S Q32; H 7642; D 9642; C - (2 HCP).
  // Unknown cards (4 cards): H AK C 32.
  // For E to satisfy WouldBid(X, P 1S), E MUST receive both HA and HK (6+7=13
  // HCP, 1-4-4-4), giving W C32 (2 HCP, passes).
  nlohmann::json req;
  req["hands"]["N"] = "S AJ8765; H J85; D -; C KJ86;";
  req["hands"]["S"] = "S KT9; H 93; D AQ853; C AQ9;";
  req["hands"]["E"] = "S 4; H QT; D KJT7; C T754;";
  req["hands"]["W"] = "S Q32; H 7642; D 9642; C -;";
  req["unknown_cards"] = "H AK C 32";
  req["trump"] = "SPADES";
  req["leader"] = "NORTH";
  req["min_tricks"] = 12;
  req["num_iters"] = 4;
  req["num_threads"] = 1;
  req["requirements"]["E"]["would_bid"] = nlohmann::json::array(
      {{{"bid", "X"}, {"after", "P 1S"}}});
  req["requirements"]["W"]["would_bid"] = nlohmann::json::array(
      {{{"bid", "P"}, {"after", ""}}});

  int status_code = 0;
  std::string body = engine.SolveJson(req.dump(), &status_code);
  ASSERT_EQ(status_code, 200);
  nlohmann::json res = nlohmann::json::parse(body);
  ASSERT_TRUE(res["success"] == true);
  ASSERT_TRUE(res.contains("all_hands"));
  ASSERT_GE(res["all_hands"].size(), 1u);
  WouldBid east_x("X", "P 1S");
  WouldBid west_p("P", "");
  for (const auto &board : res["all_hands"]) {
    uint64_t eh = ParseHand(board["E"].get<std::string>());
    uint64_t wh = ParseHand(board["W"].get<std::string>());
    EXPECT_TRUE(east_x.MeetsRequirement(eh)) << "East hand: " << board["E"];
    EXPECT_TRUE(west_p.MeetsRequirement(wh)) << "West hand: " << board["W"];
  }
}

TEST(ServerTest, WebServerSolveJsonNineCardHeartsNoFalseFailureNodes) {
  WebServer engine;
  nlohmann::json req = {
      {"hands",
       {{"N", "S 532; H T7; D T32; C 6;"},
        {"E", ""},
        {"S", "S K9; H -; D A854; C AKJ;"},
        {"W", ""}}},
      {"unknown_cards", "S AJTQ64 D KQJ976 C T43Q98"},
      {"trump", "HEARTS"},
      {"leader", "NORTH"},
      {"min_tricks", 6},
      {"num_iters", 200},
      {"num_threads", 16}};

  int status_code = 0;
  std::string body = engine.SolveJson(req.dump(), &status_code);
  ASSERT_EQ(status_code, 200);
  nlohmann::json res = nlohmann::json::parse(body);
  ASSERT_TRUE(res["success"] == true);
  ASSERT_TRUE(res.contains("tree"));

  int min_tricks = res["tricks_won"].get<int>();
  ASSERT_EQ(min_tricks, 6);

  int failure_leaf_boards = 0;
  std::function<void(const nlohmann::json &)> verify_node =
      [&](const nlohmann::json &n) {
        bool is_fail = n.value("failure", false);
        int ns = n.value("ns_tricks", 0);
        std::string lbl = n.value("label", "");
        std::string cond = n.value("condition", "");
        if (is_fail) {
          EXPECT_LT(ns, min_tricks)
              << "Failure node claims N/S won >= target tricks (" << ns
              << " >= " << min_tricks << "): label=" << lbl
              << " cond=" << cond;
          if (n.contains("boards")) {
            failure_leaf_boards += static_cast<int>(n["boards"].size());
          }
        }
        if (n.contains("children")) {
          // Sibling branches must not have contradictory/duplicate conditions
          // where one says "if <seat> plays <CARD>" and a sibling trick node
          // starts with "(<CARD>)".
          std::vector<std::string> fail_play_cards;
          std::vector<std::string> action_lead_cards;
          for (const auto &c : n["children"]) {
            std::string c_cond = c.value("condition", "");
            if (c.value("failure", false) &&
                c_cond.find(" plays ") != std::string::npos) {
              size_t pos = c_cond.rfind(' ');
              if (pos != std::string::npos) {
                fail_play_cards.push_back(c_cond.substr(pos + 1));
              }
            } else if (!c.value("failure", false) &&
                       c_cond.size() >= 4 && c_cond[0] == '(' &&
                       c_cond[3] == ')') {
              action_lead_cards.push_back(c_cond.substr(1, 2));
            }
          }
          for (const auto &fc : fail_play_cards) {
            for (const auto &ac : action_lead_cards) {
              EXPECT_NE(fc, ac)
                  << "Failure condition 'plays " << fc
                  << "' contradicts sibling action condition starting with '("
                  << ac << ")' under node: " << lbl;
            }
          }
          for (const auto &c : n["children"]) {
            verify_node(c);
          }
        }
      };

  verify_node(res["tree"]);
  EXPECT_EQ(failure_leaf_boards, res["failure_boards"].get<int>());

  // Verify Trick 1 children have winner conditions ("if ... wins ...") rather
  // than raw trick strings like "(D_) DA (D_) D3", and "if S wins the CJ" has
  // a single collapsed CK -> CA line without splitting on equivalent spot cards
  // S5/S3/S2.
  const auto &tree_root = res["tree"];
  ASSERT_TRUE(tree_root.contains("children"));
  ASSERT_FALSE(tree_root["children"].empty());
  auto check_t1_node = [](const nlohmann::json &t1) {
    if (!t1.contains("children") || t1["children"].size() <= 1) return;
    for (const auto &branch : t1["children"]) {
      std::string b_cond = branch.value("condition", "");
      EXPECT_NE(b_cond.find("wins"), std::string::npos)
          << "Expected winner condition under " << t1.value("label", "")
          << ", got: " << b_cond;
      if (b_cond == "if S wins the CJ") {
        // Because Trick 2 is collapsed directly into the 'if S wins the CJ'
        // node rather than splitting into S3 vs S5 spot-card variants,
        // branch itself is the #2 trick node (not an '<Card> is led' container).
        std::string b_label = branch.value("label", "");
        EXPECT_EQ(b_label.rfind("#2: ", 0), 0u)
            << "Expected single collapsed #2 node under 'if S wins the CJ'"
            << ", got: " << b_label;
      }
    }
  };
  if (tree_root.value("label", "").rfind("#1: ", 0) == 0) {
    check_t1_node(tree_root);
  } else {
    for (const auto &rc : tree_root["children"]) {
      if (rc.value("label", "").rfind("#1: ", 0) == 0) {
        check_t1_node(rc);
      }
    }
  }
}

TEST(ServerTest,
     CollapseRedundantNodesPreservesConditionWhenChildConditionIsRedundant) {
  std::set<int> b0 = {0};
  std::set<int> b1 = {1};
  ConditionalLine leaf0(b0);
  ConditionalLine leaf1(b1);

  // Under "if E wins the CQ", a container ConditionalLine has a single
  // TrickPlayCondition("(D_) DA (D_) D3") child.
  ConditionalLine trick2_e;
  trick2_e.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("D_", "DA", b0),
      GeneralizedDemiStruct("D_", "D3", b0), b0, /*ldr=*/1));
  trick2_e.AddCondition(new WinnerPlayCondition(2), leaf0);

  ConditionalLine e_wins_container;
  e_wins_container.AddCondition(
      new TrickPlayCondition("(D_) DA (D_) D3"), trick2_e);

  ConditionalLine trick2_s;
  trick2_s.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("__", "CK", b1),
      GeneralizedDemiStruct("C_", "S2", b1), b1, /*ldr=*/2));
  trick2_s.AddCondition(new WinnerPlayCondition(2), leaf1);

  ConditionalLine trick1;
  trick1.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("C_", "C6", {0, 1}),
      GeneralizedDemiStruct("__", "CJ", {0, 1}), {0, 1}, /*ldr=*/0));
  trick1.AddCondition(
      new WinnerPlayCondition(1, std::vector<std::string>{"CQ"}),
      e_wins_container);
  trick1.AddCondition(
      new WinnerPlayCondition(2, std::vector<std::string>{"CJ"}),
      trick2_s);

  int node_id = 0;
  auto tree = BuildTreeFromConditionalLine(trick1, node_id);
  ASSERT_NE(tree, nullptr);
  ASSERT_EQ(tree->children.size(), 2u);
  EXPECT_EQ(tree->children[0]->label, "#2: (D_) DA (D_) D3");
  EXPECT_EQ(tree->children[0]->condition, "if E wins the CQ");
  EXPECT_EQ(tree->children[1]->label, "#2: CK (__) S2 (C_)");
  EXPECT_EQ(tree->children[1]->condition, "if S wins the CJ");
}

TEST(ServerTest, BranchSolveUsesBranchDealCountAsDenominator) {
  WebServer engine;
  nlohmann::json base_req = {
      {"hands",
       {{"N", "S A2; H A2; D -; C -;"},
        {"E", ""},
        {"S", "S 43; H 43; D -; C -;"},
        {"W", ""}}},
      {"unknown_cards", "S KQJT H KQJT"},
      {"trump", "NOTRUMP"},
      {"leader", "SOUTH"},
      {"min_tricks", 2},
      {"num_iters", 20},
      {"num_threads", 4}};

  int status_code = 0;
  std::string base_body = engine.SolveJson(base_req.dump(), &status_code);
  ASSERT_EQ(status_code, 200);
  nlohmann::json base_res = nlohmann::json::parse(base_body);
  ASSERT_TRUE(base_res["success"] == true);
  EXPECT_EQ(base_res["total_boards"].get<int>(), 20);

  // Pick a branch subset of 10 boards out of the 20 deals.
  std::vector<int> branch_ids = {0, 2, 4, 6, 8, 10, 12, 14, 16, 18};
  std::set<int> branch_set(branch_ids.begin(), branch_ids.end());

  nlohmann::json branch_req = {
      {"hands",
       {{"N", "S 2; H A2; D -; C -;"},
        {"E", ""},
        {"S", "S 4; H 43; D -; C -;"},
        {"W", ""}}},
      {"unknown_cards", "S JT H KQJT"},
      {"trump", "NOTRUMP"},
      {"leader", "NORTH"},
      {"min_tricks", 1},
      {"num_iters", 20},
      {"num_threads", 4},
      {"start_trick_num", 2},
      {"initial_ns_tricks", 1},
      {"reuse_deals", true},
      {"replay_tricks", nlohmann::json::array({{"S3", "__", "SA", "__"}})},
      {"branch_board_ids", branch_ids},
      {"cur_trick", {"HA"}}};

  status_code = 0;
  std::string branch_body = engine.SolveJson(branch_req.dump(), &status_code);
  ASSERT_EQ(status_code, 200) << branch_body;
  nlohmann::json branch_res = nlohmann::json::parse(branch_body);
  ASSERT_TRUE(branch_res["success"] == true);
  EXPECT_EQ(branch_res["total_boards"].get<int>(), 10);
  EXPECT_EQ(branch_res["success_boards"].get<int>() +
                branch_res["failure_boards"].get<int>(),
            10);
  ASSERT_TRUE(branch_res.contains("active_board_ids"));
  EXPECT_EQ(branch_res["active_board_ids"].get<std::vector<int>>(), branch_ids);
  ASSERT_TRUE(branch_res.contains("tree"));
  EXPECT_EQ(branch_res["tree"]["total_boards"].get<int>(), 10);

  for (const auto &fh : branch_res["failure_sample_hands"]) {
    int bid = fh["board_id"].get<int>();
    EXPECT_GT(branch_set.count(bid), 0u)
        << "Non-branch board " << bid << " included in failure_sample_hands";
  }
}

TEST(ServerTest, PruneEmptyBranchesClearsSingleSurvivingStateCondition) {
  std::set<int> empty_boards;
  std::set<int> b0 = {0};
  std::set<int> b1 = {1};
  std::set<int> all_boards = {0, 1};

  ConditionalLine leaf_empty(empty_boards);
  ConditionalLine leaf0(b0);
  ConditionalLine leaf1(b1);

  // Empty branch: [if DQ is good] -> #9: DQ (D_) D2 (D_) (0 boards after Step 2)
  ConditionalLine trick9_dq;
  trick9_dq.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("D_", "DQ", empty_boards),
      GeneralizedDemiStruct("D_", "D2", empty_boards), empty_boards,
      /*ldr=*/0));
  trick9_dq.AddCondition(new WinnerPlayCondition(0), leaf_empty);

  // Surviving branch: [if DQ is not good] -> Declarer leads:
  //   [if E discarded on S] #9: SJ (__) D5 (S_) (board 0)
  //   [if E did not discard on S] #9: CK (C_) C9 (C_) (board 1)
  ConditionalLine trick9_sj;
  trick9_sj.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("__", "SJ", b0),
      GeneralizedDemiStruct("S_", "D5", b0), b0, /*ldr=*/0));
  trick9_sj.AddCondition(new WinnerPlayCondition(0), leaf0);

  ConditionalLine trick9_ck;
  trick9_ck.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("C_", "CK", b1),
      GeneralizedDemiStruct("C_", "C9", b1), b1, /*ldr=*/0));
  trick9_ck.AddCondition(new WinnerPlayCondition(0), leaf1);

  ConditionalLine disc_split;
  disc_split.AddCondition(new PlayerDiscardedCondition(1, SPADES, true),
                          trick9_sj);
  disc_split.AddCondition(new PlayerDiscardedCondition(1, SPADES, false),
                          trick9_ck);

  ConditionalLine dq_split;
  CardType dq = Card::GetSuitedCard(DIAMONDS, 12);
  dq_split.AddCondition(new IsCardGoodCondition(dq, true), trick9_dq);
  dq_split.AddCondition(new IsCardGoodCondition(dq, false), disc_split);

  ConditionalLine trick8;
  trick8.SetAction(GeneralizedTrick(
      GeneralizedDemiStruct("S_", "S9", all_boards),
      GeneralizedDemiStruct("__", "SA", all_boards), all_boards, /*ldr=*/2));
  trick8.AddCondition(new WinnerPlayCondition(0), dq_split);

  int node_id = 0;
  auto tree = BuildTreeFromConditionalLine(trick8, node_id, /*trick_num=*/8,
                                           /*root_total=*/2);
  ASSERT_NE(tree, nullptr);
  AccumulateFailureCounts(tree);
  PruneEmptyBranches(tree);
  CollapseRedundantNodes(tree);

  // Under #8, the vacuous "[if DQ is not good]" condition should be cleared and
  // collapsed so the single "Declarer leads" node has an empty condition and
  // directly holds the two "[if E discarded on S]" / "[if E did not discard on
  // S]" children.
  ASSERT_EQ(tree->label, "#8: S9 (S_) SA (__)");
  ASSERT_EQ(tree->children.size(), 1u);
  const auto &decl_leads = tree->children[0];
  EXPECT_EQ(decl_leads->type, "condition");
  EXPECT_EQ(decl_leads->label, "Declarer leads");
  EXPECT_EQ(decl_leads->condition, "");
  ASSERT_EQ(decl_leads->children.size(), 2u);
  EXPECT_EQ(decl_leads->children[0]->condition, "if E discarded on S");
  EXPECT_EQ(decl_leads->children[0]->label, "#9: SJ (__) D5 (S_)");
  EXPECT_EQ(decl_leads->children[1]->condition, "if E did not discard on S");
  EXPECT_EQ(decl_leads->children[1]->label, "#9: CK (C_) C9 (C_)");
}

TEST(ServerTest, RotatedDeclarerFrontendSeatMappingAndSolve) {
  int port = 18089;
  WebServer server("127.0.0.1", port);
  ASSERT_TRUE(server.Start(/*async=*/true));
  std::this_thread::sleep_for(std::chrono::milliseconds(150));

  httplib::Client client("127.0.0.1", port);
  client.set_keep_alive(false);
  client.set_read_timeout(60, 0);

  auto res_index = client.Get("/");
  ASSERT_TRUE(res_index);
  ASSERT_EQ(res_index->status, 200);
  EXPECT_NE(res_index->body.find("N=Decl · E=LHO · S=Dummy · W=RHO"),
            std::string::npos);
  EXPECT_NE(res_index->body.find("summaryBoundsHand1Header"),
            std::string::npos);
  EXPECT_NE(res_index->body.find("summaryBoundsHand2Header"),
            std::string::npos);
  EXPECT_NE(res_index->body.find("summaryHonorHand1Header"),
            std::string::npos);
  EXPECT_NE(res_index->body.find("summaryHonorHand2Header"),
            std::string::npos);

  auto res_app_js = client.Get("/app.js");
  ASSERT_TRUE(res_app_js);
  ASSERT_EQ(res_app_js->status, 200);
  EXPECT_NE(res_app_js->body.find("function getRotationSeatMap"),
            std::string::npos);
  EXPECT_NE(res_app_js->body.find("function getTableCompassDealHands"),
            std::string::npos);
  EXPECT_NE(res_app_js->body.find("function formatInvariantRuleForRotation"),
            std::string::npos);

  auto res_tabs_js = client.Get("/analysis_tabs.js");
  ASSERT_TRUE(res_tabs_js);
  ASSERT_EQ(res_tabs_js->status, 200);
  EXPECT_NE(res_tabs_js->body.find("getTableCompassDealHands"),
            std::string::npos);
  EXPECT_NE(res_tabs_js->body.find("formatInvariantRuleForRotation"),
            std::string::npos);

  auto res_tree_js = client.Get("/decision_tree.js");
  ASSERT_TRUE(res_tree_js);
  ASSERT_EQ(res_tree_js->status, 200);
  EXPECT_NE(res_tree_js->body.find("getTableCompassDealHands(activeTracedDeal)"),
            std::string::npos);

  // Solve a rotated South-declarer finesse deal (South rotated to N, North to S,
  // West/LHO in solver E/hand 1, East/RHO in solver W/hand 2).
  nlohmann::json solve_req = {
      {"hands",
       {{"N", "S AQ; H -; D -; C -;"},
        {"E", ""},
        {"S", "S 87; H -; D -; C -;"},
        {"W", ""}}},
      {"unknown_cards", "S K432"},
      {"trump", "SPADES"},
      {"leader", "SOUTH"},
      {"min_tricks", 2},
      {"num_iters", 20},
      {"num_threads", 2}};
  auto res_solve =
      client.Post("/api/solve", solve_req.dump(), "application/json");
  ASSERT_TRUE(res_solve);
  ASSERT_EQ(res_solve->status, 200);
  nlohmann::json solve_json = nlohmann::json::parse(res_solve->body);
  ASSERT_TRUE(solve_json["success"] == true);
  ASSERT_TRUE(solve_json.contains("distribution_summary"));
  ASSERT_TRUE(solve_json.contains("sample_hands"));
  ASSERT_FALSE(solve_json["sample_hands"].empty());

  server.Stop();

  // Execute the frontend JS functions in Node (when available) to verify:
  // 1) Declarer seat mapping hints for N, S, E, W
  // 2) Reversible single-dummy N/S rotation in applyDeclarerRotation
  // 3) Distribution Summary headers & single-pass composite rule replacement
  // 4) Un-rotated Sample Hands, Compare Lines cards, and Inspector banner
  EXPECT_EQ(RunNodeVmScript(R"NODE(
const { sb: sandbox, getEl } = createDomSandbox({
  updateDealSvg: () => {},
  updateProposeLineBarUI: () => {},
  updateLeadStat: () => {},
  parseHandToSuits: (str) => {
    const out = { S: "-", H: "-", D: "-", C: "-" };
    (str || "").split(";").forEach(part => {
      const m = part.trim().match(/^([SHDC])\s+(.+)$/i);
      if (m) out[m[1].toUpperCase()] = m[2].trim();
    });
    return out;
  },
  countHandCards: (str) => {
    const suits = sandbox.parseHandToSuits(str);
    let n = 0;
    ["S", "H", "D", "C"].forEach(s => {
      if (suits[s] && suits[s] !== "-") n += suits[s].length;
    });
    return n;
  },
  getSeatIndex: (s) => ({ N: 0, NORTH: 0, E: 1, EAST: 1, S: 2, SOUTH: 2, W: 3, WEST: 3 }[String(s).toUpperCase()] || 0),
  getSeatName: (idx) => ["N", "E", "S", "W"][((idx % 4) + 4) % 4],
  getTrumpCode: () => "S",
  extractTrickString: () => "",
  tokenizeTrick: () => []
});
vm.runInContext(fs.readFileSync(staticDir + "/app.js", "utf8"), sandbox);
vm.runInContext(fs.readFileSync(staticDir + "/analysis_tabs.js", "utf8"), sandbox);
vm.runInContext(fs.readFileSync(staticDir + "/decision_tree.js", "utf8"), sandbox);

const assert = (cond, msg) => {
  if (!cond) {
    console.error("Assertion failed:", msg);
    process.exit(1);
  }
};

// 1. Test single-dummy N/S rotation reversibility & idempotence
getEl("inputNorth").value = "S AQ; H -; D -; C -;";
getEl("inputSouth").value = "S 87; H -; D -; C -;";
getEl("inputEast").value = "";
getEl("inputWest").value = "";
sandbox.updateDeclarerBarUI("N");
assert(getEl("declarerMappingHint").textContent === "N=Decl · E=LHO · S=Dummy · W=RHO",
       "N declarer hint");

// Toggle N -> S: swaps N and S
sandbox.applyDeclarerRotation("S", false);
assert(getEl("inputNorth").value === "S 87; H -; D -; C -;", "N->S swap North");
assert(getEl("inputSouth").value === "S AQ; H -; D -; C -;", "N->S swap South");
assert(getEl("declarerMappingHint").textContent === "N=S(Decl) · E=W(LHO) · S=N(Dummy) · W=E(RHO)",
       "S declarer hint");
assert(getEl("modalDeclarerHint").textContent === "N=S(Decl) · E=W(LHO) · S=N(Dummy) · W=E(RHO)",
       "S modal declarer hint");

// Clicking S again is a no-op on single-dummy hands
sandbox.applyDeclarerRotation("S", false);
assert(getEl("inputNorth").value === "S 87; H -; D -; C -;", "S->S idempotent North");

// Toggle S -> N: swaps back
sandbox.applyDeclarerRotation("N", false);
assert(getEl("inputNorth").value === "S AQ; H -; D -; C -;", "S->N restore North");
assert(getEl("inputSouth").value === "S 87; H -; D -; C -;", "S->N restore South");

// 2. Test invariant rule single-pass replacement for N, S, E, W
const compositeRule = "OrInvariant(E has the SK, W has the SQ)";
assert(sandbox.formatInvariantRuleForRotation(compositeRule, "N") ===
       "OrInvariant(E has the SK, W has the SQ)", "Composite rule N");
assert(sandbox.formatInvariantRuleForRotation(compositeRule, "S") ===
       "OrInvariant(W has the SK, E has the SQ)", "Composite rule S no collision");
assert(sandbox.formatInvariantRuleForRotation(compositeRule, "E") ===
       "OrInvariant(S has the SK, N has the SQ)", "Composite rule E");
assert(sandbox.formatInvariantRuleForRotation(compositeRule, "W") ===
       "OrInvariant(N has the SK, S has the SQ)", "Composite rule W");

const lengthRule = "OrInvariant(E length in Spades is always 2, hand 1 length in Hearts is between 1 and 3)";
assert(sandbox.formatInvariantRuleForRotation(lengthRule, "S") ===
       "OrInvariant(W length in Spades is always 2, Hand 1 (West) length in Hearts is between 1 and 3)",
       "Length rule S");
assert(sandbox.formatInvariantRuleForRotation("hand 2 always contains the DA", "S") ===
       "Hand 2 (East) always contains the DA", "Hand 2 rule S");

// 3. Test renderDistributionSummary updates headers and rules for N, S, E, W declarers
const distInput = {
  total_deals: 10,
  invariant_rules: [
    "hand 1 always contains the SK",
    "hand 2 length in Spades is always 2",
    "OrInvariant(E has the HA, W has the HK)"
  ],
  suit_bounds: { S: { min_hand1: 1, max_hand1: 3, min_hand2: 2, max_hand2: 2, min_combined: 3, max_combined: 5 } },
  honor_stats: {}
};

for (const [seat, lhoName, rhoName, lhoShort, rhoShort] of [
  ["N", "East", "West", "E", "W"],
  ["S", "West", "East", "W", "E"],
  ["E", "South", "North", "S", "N"],
  ["W", "North", "South", "N", "S"]
]) {
  sandbox.updateDeclarerBarUI(seat);
  sandbox.renderDistributionSummary(distInput);
  assert(getEl("summaryBoundsHand1Header").textContent === `Hand 1 (${lhoName}) Range`, `Bounds H1 header ${seat}`);
  assert(getEl("summaryBoundsHand2Header").textContent === `Hand 2 (${rhoName}) Range`, `Bounds H2 header ${seat}`);
  assert(getEl("summaryHonorHand1Header").textContent === `Hand 1 (${lhoName}) %`, `Honor H1 header ${seat}`);
  assert(getEl("summaryHonorHand2Header").textContent === `Hand 2 (${rhoName}) %`, `Honor H2 header ${seat}`);
  const renderedRules = getEl("summaryRulesList").children.map(li => li.textContent);
  assert(renderedRules[0] === `Hand 1 (${lhoName}) always contains the SK`, `Rendered rule 0 ${seat}`);
  assert(renderedRules[1] === `Hand 2 (${rhoName}) length in Spades is always 2`, `Rendered rule 1 ${seat}`);
  assert(renderedRules[2] === `OrInvariant(${lhoShort} has the HA, ${rhoShort} has the HK)`, `Rendered rule 2 ${seat}`);
}

// 4. Test getTableCompassDealHands, renderSampleHands, createCompareDealCard, and showNodeInspector for N, S, E, W
const rotDeal = {
  board_id: 0,
  N: "S AK; H -; D -; C -;", // Declarer
  E: "S QJ; H -; D -; C -;", // LHO (hand 1)
  S: "S 32; H -; D -; C -;", // Dummy
  W: "S T9; H -; D -; C -;"  // RHO (hand 2/3)
};

const extractBoxSeatMap = (cardEl) => {
  const out = {};
  const walk = (el) => {
    if (!el) return;
    if (el.className === "sample-hand-box") {
      const seat = el.children[0].textContent;
      const spades = el.children[1].children[1].textContent;
      out[seat] = spades;
    }
    (el.children || []).forEach(walk);
  };
  walk(cardEl);
  return out;
};

for (const [seat, expectedBoxes, expectedBanner] of [
  ["N", { NORTH: "AK", EAST: "QJ", SOUTH: "32", WEST: "T9" }, ["W", "T9", "E", "QJ"]],
  ["S", { SOUTH: "AK", WEST: "QJ", NORTH: "32", EAST: "T9" }, ["W", "QJ", "E", "T9"]],
  ["E", { EAST: "AK", SOUTH: "QJ", WEST: "32", NORTH: "T9" }, ["S", "QJ", "N", "T9"]],
  ["W", { WEST: "AK", NORTH: "QJ", EAST: "32", SOUTH: "T9" }, ["N", "QJ", "S", "T9"]]
]) {
  sandbox.updateDeclarerBarUI(seat);
  sandbox.renderSampleHands([rotDeal]);
  const sampleCardMap = extractBoxSeatMap(getEl("sampleHandsGrid").children[0]);
  for (const [dir, ranks] of Object.entries(expectedBoxes)) {
    assert(sampleCardMap[dir] === ranks, `SampleHands ${seat} ${dir} expected ${ranks}, got ${sampleCardMap[dir]}`);
  }
  const cmpCard = sandbox.createCompareDealCard(rotDeal, 0, 0);
  const cmpCardMap = extractBoxSeatMap(cmpCard);
  for (const [dir, ranks] of Object.entries(expectedBoxes)) {
    assert(cmpCardMap[dir] === ranks, `CompareCard ${seat} ${dir} expected ${ranks}, got ${cmpCardMap[dir]}`);
  }
  vm.runInContext("activeTracedBoardId = 0; activeTracedDeal = " + JSON.stringify(rotDeal) + ";", sandbox);
  sandbox.showNodeInspector({ label: "Leaf", boards: [0] });
  const bannerHtml = getEl("inspectorContent").children[0].innerHTML;
  assert(bannerHtml.includes(`<strong>${expectedBanner[0]}:</strong> <span class="card-suit-s">♠</span>${expectedBanner[1]}`),
         `Inspector banner ${seat} first defender: ${bannerHtml}`);
  assert(bannerHtml.includes(`<strong>${expectedBanner[2]}:</strong> <span class="card-suit-s">♠</span>${expectedBanner[3]}`),
         `Inspector banner ${seat} second defender: ${bannerHtml}`);
}

// 5. Test 'H' honor wildcard notation in frontend formatter & card parser
assert(sandbox.formatCardTokensForFrontend("#1: S8 (SX) SA (Sx) / HX") ===
       "#1: S8 (SH) SA (Sx) / HH", "Honor wildcard X->H formatting");
assert(sandbox.formatCardTokensForFrontend("if W plays DX, when E wins CX") ===
       "if W plays DH, when E wins CH", "Condition X->H formatting");
assert(sandbox.formatCardTokensForFrontend("1S - X - XX - P") ===
       "1S - X - XX - P", "Auction X/XX untouched");

const pSpadeHonor = sandbox.parseSingleCardToken("(SX)", "S", "S");
assert(pSpadeHonor.suit === "S" && pSpadeHonor.rankStr === "H" &&
       pSpadeHonor.displayStr === "♠H" && pSpadeHonor.rankVal === 10.5,
       "parseSingleCardToken (SX) -> ♠H");

const pHeartHonor = sandbox.parseSingleCardToken("(HX)", "H", "S");
assert(pHeartHonor.suit === "H" && pHeartHonor.rankStr === "H" &&
       pHeartHonor.displayStr === "♥H" && pHeartHonor.rankVal === 10.5,
       "parseSingleCardToken (HX) -> ♥H");

const pHeartHonorDirect = sandbox.parseSingleCardToken("HH", "H", "S");
assert(pHeartHonorDirect.suit === "H" && pHeartHonorDirect.rankStr === "H" &&
       pHeartHonorDirect.displayStr === "♥H",
       "parseSingleCardToken HH -> ♥H");

const pHeartAce = sandbox.parseSingleCardToken("HA", "H", "S");
assert(pHeartAce.suit === "H" && pHeartAce.rankStr === "A" &&
       pHeartAce.displayStr === "♥A",
       "parseSingleCardToken HA -> ♥A");

// 6. Test finalist lines 10,000-deal out-of-sample UI display and switching
const finalistData = {
  success: true,
  tricks_won: 10,
  total_boards: 100,
  covered_boards: 71,
  success_boards: 71,
  failure_boards: 29,
  eval_total_boards: 10000,
  eval_success_boards: 7381,
  eval_failure_boards: 2619,
  solve_ms: 950.0,
  eval_ms: 820.0,
  invariant_ms: 4.2,
  best_lead: "S2",
  tree: { id: 0, label: "Root 1", children: [] },
  all_hands: Array.from({ length: 100 }, (_, i) => ({
    board_id: i,
    succeeded: i < 71,
    N: "S AK;", E: "S QJ;", S: "S 32;", W: "S T9;"
  })),
  lines: [
    {
      index: 0,
      label: "Line 1: #1: (S2) S3 (ST) SK -> #2: HA",
      best_lead: "S2",
      covered_boards: 71,
      covered_board_ids: Array.from({ length: 71 }, (_, i) => i),
      eval_total_boards: 10000,
      eval_covered_boards: 7381,
      tree: { id: 0, label: "Root 1", children: [] }
    },
    {
      index: 1,
      label: "Line 2: #1: (S2) S3 (ST) SK -> #2: HT -> H9",
      best_lead: "S2",
      covered_boards: 73,
      covered_board_ids: Array.from({ length: 73 }, (_, i) => i),
      eval_total_boards: 10000,
      eval_covered_boards: 7345,
      tree: { id: 0, label: "Root 2", children: [] }
    },
    {
      index: 2,
      label: "Line 3: #1: (S2) S3 (ST) SK -> #2: HT -> HA",
      best_lead: "S2",
      covered_boards: 74,
      covered_board_ids: Array.from({ length: 74 }, (_, i) => i),
      eval_total_boards: 10000,
      eval_covered_boards: 7210,
      tree: { id: 0, label: "Root 3", children: [] }
    }
  ]
};

assert(sandbox.formatSolveTimingText(finalistData, "1775.0") ===
       "solve: 0.950 s, eval: 0.82 s, invariant: 4.2 ms",
       "formatSolveTimingText with eval_ms");
const hc0 = sandbox.getHeadlineSolveCounts(finalistData);
assert(hc0.hasEval && hc0.total === 10000 && hc0.success === 7381 &&
       hc0.failure === 2619 && hc0.sampleTotal === 100,
       "getHeadlineSolveCounts prefers 10k eval");
assert(sandbox.formatBoardRatioText(hc0.success, hc0.total) ===
       "7,381/10,000 (73.8%)",
       "formatBoardRatioText locale formatting");

vm.runInContext(
  "emitSentryMetricCount = () => {}; " +
  "renderSolveTree = () => {}; " +
  "currentSolveData = " + JSON.stringify(finalistData) + "; " +
  "originalSolveSnapshot = { inputs: {}, data: " +
  JSON.stringify(finalistData) + " }; " +
  "proposedAltLines = [];",
  sandbox
);
sandbox.populateEquivalentLinesControls(finalistData, 0);
assert(getEl("equivalentLinesBadge").textContent === "3 Finalist Lines",
       "Finalist Lines badge text");
assert(getEl("equivalentLinesHint").textContent ===
       "Ranked on 10,000 deals — switch to inspect:",
       "Finalist Lines 10k hint text");
const selOpts = getEl("equivalentLineSelect").children;
assert(selOpts[0].textContent.startsWith("73.8% "),
       "Dropdown option 0 uses 10k eval percentage");
assert(selOpts[1].textContent.startsWith("73.5% "),
       "Dropdown option 1 uses 10k eval percentage");

// Switching to Finalist Line 2 updates statSuccess / statFailure to 10k counts
sandbox.selectEquivalentLine(1);
assert(getEl("statSuccess").textContent === "7,345/10,000 (73.5%)",
       "selectEquivalentLine(1) statSuccess: " +
       getEl("statSuccess").textContent);
assert(getEl("statFailure").textContent === "2,655/10,000 (26.6%)",
       "selectEquivalentLine(1) statFailure: " +
       getEl("statFailure").textContent);
assert(sandbox.parseDealCountInput("10,000", 10000) === 10000,
       "parseDealCountInput handles comma-formatted 10,000");
assert(sandbox.parseDealCountInput("25,000", 10000) === 25000,
       "parseDealCountInput handles comma-formatted 25,000");
assert(sandbox.parseDealCountInput("0", 10000) === 0,
       "parseDealCountInput preserves explicit 0");
assert(getEl("compareLinesHint").textContent === "3 of 3 selected",
       "Compare Lines auto-selects all 3 distinct finalists: " +
       getEl("compareLinesHint").textContent);
assert(getEl("compareLinesResults").children.length === 3,
       "Compare Lines renders all 3 pairwise comparisons");

// Distinct covered-board sets that happen to tie on sample count without eval
// are still labeled Finalist Lines rather than Equivalent Lines.
const tiedSampleDistinct = {
  success: true,
  tricks_won: 6,
  total_boards: 100,
  covered_boards: 75,
  success_boards: 75,
  failure_boards: 25,
  best_lead: "HT",
  tree: { id: 0, label: "Root A", children: [] },
  lines: [
    {
      index: 0,
      label: "Line 1",
      best_lead: "HT",
      covered_boards: 75,
      covered_board_ids: [0, 1, 2, 3, 4],
      tree: { id: 0, label: "Root A", children: [] }
    },
    {
      index: 1,
      label: "Line 2",
      best_lead: "C6",
      covered_boards: 75,
      covered_board_ids: [0, 1, 2, 5, 6],
      tree: { id: 0, label: "Root B", children: [] }
    }
  ]
};
vm.runInContext(
  "selectedCompareLineIndices.clear(); " +
  "currentSolveData = " + JSON.stringify(tiedSampleDistinct) + "; " +
  "originalSolveSnapshot = { inputs: {}, data: " +
  JSON.stringify(tiedSampleDistinct) + " }; " +
  "proposedAltLines = [];",
  sandbox
);
sandbox.populateEquivalentLinesControls(tiedSampleDistinct, 0);
assert(getEl("equivalentLinesBadge").textContent === "2 Finalist Lines",
       "Tied count on distinct covered sets shows Finalist Lines badge: " +
       getEl("equivalentLinesBadge").textContent);

// 7. Test unified inspector & PDF path model: condition banners, condition-only
// branches before Trick 1, unselected root placeholder, all 5 cur_trick presets,
// click-to-highlight indexing, feedback snapshots, and PDF parity.
{
  const { sb: sb2, getEl: getEl2 } = createDomSandbox();
  for (const scriptName of [
    "app.js",
    "solver_api.js",
    "deal_svg.js",
    "analysis_tabs.js",
    "decision_tree.js",
    "telemetry_and_help.js",
    "pdf_export.js"
  ]) {
    vm.runInContext(fs.readFileSync(staticDir + "/" + scriptName, "utf8"), sb2);
  }

  const walkEls = (root, pred, acc = []) => {
    if (!root) return acc;
    if (pred(root)) acc.push(root);
    (root.children || []).forEach(ch => walkEls(ch, pred, acc));
    return acc;
  };
  const hasClass = (el, cls) =>
    String(el.className || "").split(/\s+/).includes(cls) ||
    (el.classList && el.classList.contains(cls));
  const getChipTexts = (rowEl) => {
    const chipsRow = (rowEl.children || []).find(c => hasClass(c, "card-chips-row"));
    if (!chipsRow) return [];
    return chipsRow.children.map(chip =>
      String(chip.innerHTML || "").replace(/<[^>]+>/g, "")
    );
  };
  const getBannerTexts = (container) =>
    walkEls(container, el => hasClass(el, "trick-condition-banner"))
      .map(b => (b.children[1] ? b.children[1].textContent : b.textContent));

  // 7a. Unselected root node with zero tricks and zero conditions renders root placeholder
  const emptyRoot = {
    id: "node_root",
    type: "condition",
    label: "Declarer leads",
    total_boards: 100,
    success_boards: 80,
    failure_boards: 20,
    children: []
  };
  sb2.attachParentPointers(emptyRoot);
  sb2.showNodeInspector(emptyRoot);
  const rootPlaceholders = walkEls(getEl2("inspectorContent"), el => hasClass(el, "inspector-placeholder"));
  assert(rootPlaceholders.length === 1 &&
         rootPlaceholders[0].textContent.includes("Root node selected"),
         "Unselected root with 0 tricks and 0 conditions renders Root node selected");

  // 7b. Condition-only branch before Trick 1 & unmatched failure leaf without tricks
  const condRoot = {
    id: "r1",
    type: "condition",
    label: "Declarer leads",
    total_boards: 50,
    success_boards: 40,
    failure_boards: 10,
    children: [
      {
        id: "c_state",
        type: "condition",
        label: "C6 is led",
        condition: "if SA is good",
        total_boards: 50,
        success_boards: 30,
        failure_boards: 5,
        children: []
      },
      {
        id: "c_fail",
        type: "outcome",
        failure: true,
        label: "Hand Failed (5/50 boards) (0 tricks won by N/S)",
        condition: "if E plays DX",
        total_boards: 50,
        failure_boards: 5,
        boards: [4, 5],
        children: []
      }
    ]
  };
  sb2.attachParentPointers(condRoot);

  sb2.showNodeInspector(condRoot.children[0], condRoot.children[0]);
  assert(walkEls(getEl2("inspectorContent"), el => hasClass(el, "inspector-placeholder")).length === 0,
         "Condition-only branch never shows Root node selected");
  assert(JSON.stringify(getBannerTexts(getEl2("inspectorContent"))) === JSON.stringify(["if SA is good"]),
         "Condition-only branch renders active condition banner");
  const summaryTitles0 = walkEls(getEl2("inspectorContent"), el => hasClass(el, "node-summary-title"));
  assert(summaryTitles0.length === 1 && summaryTitles0[0].textContent === "C6 is led",
         "Condition-only branch renders node summary card title");

  sb2.showNodeInspector(condRoot.children[1], condRoot.children[1]);
  assert(walkEls(getEl2("inspectorContent"), el => hasClass(el, "inspector-placeholder")).length === 0,
         "Zero-trick unmatched failure leaf never shows Root node selected");
  assert(JSON.stringify(getBannerTexts(getEl2("inspectorContent"))) === JSON.stringify(["if E plays DH"]),
         "Zero-trick failure leaf formats DX -> DH in condition banner");
  const failBanners = walkEls(getEl2("inspectorContent"), el => hasClass(el, "trick-condition-banner-failure"));
  assert(failBanners.length === 1, "Failure condition banner gets failure styling");

  // 7c. Multi-condition path renders banners above corresponding trick rows,
  // preserves trick click-to-highlight indexing, and matches PDF computeInspectorDataForNode
  getEl2("trumpSelect").value = "SPADES";
  getEl2("leaderSelect").value = "NORTH";
  getEl2("inputNorth").value = "S A87; H K2; D 5; C Q;";
  getEl2("inputSouth").value = "S KQ6; H A3; D 8; C K;";
  getEl2("inputEast").value = "";
  getEl2("inputWest").value = "";
  getEl2("inputUnknownCards").value = "S JT5432 H QJ98 D AKQ4 C AJT9";

  const multiTree = {
    id: "t1",
    type: "action",
    leader: 0,
    winner: 2,
    label: "#1: S7 (S_) SK (S_)",
    trick: "S7 (S_) SK (S_)",
    board_to_trick: { "0": "S7 S2 SK S3" },
    boards: [0, 1],
    total_boards: 20,
    success_boards: 18,
    failure_boards: 2,
    children: [
      {
        id: "cond_mid",
        type: "condition",
        label: "Declarer leads",
        condition: "when S wins",
        branch_winner: 2,
        children: [
          {
            id: "cond_sub",
            type: "condition",
            label: "Declarer leads",
            condition: "if W did not discard on S",
            children: [
              {
                id: "t2",
                type: "action",
                leader: 2,
                winner: 0,
                label: "#2: S6 (SX) SA (Sx)",
                trick: "S6 (SX) SA (Sx)",
                condition: "if E discarded on S",
                board_to_trick: { "0": "S6 SJ SA S4" },
                boards: [0],
                children: [
                  {
                    id: "fail_leaf",
                    type: "outcome",
                    failure: true,
                    label: "Hand Failed (2/20 boards)",
                    condition: "if W wins the DX",
                    boards: [1],
                    children: []
                  }
                ]
              }
            ]
          }
        ]
      }
    ]
  };
  sb2.attachParentPointers(multiTree);
  const t2Node = multiTree.children[0].children[0].children[0];
  const failLeaf = t2Node.children[0];

  vm.runInContext(
    "currentSolveData = { leader: \"NORTH\", trump: \"SPADES\", total_boards: 20, tree: null }; " +
    "currentTreeData = null; presetCurTrick = []; activeTracedBoardId = null; activeTracedDeal = null;",
    sb2
  );
  sb2.showNodeInspector(failLeaf);

  const listEl = walkEls(getEl2("inspectorContent"), el => hasClass(el, "trick-list"))[0];
  assert(listEl, "Multi-condition path renders .trick-list");
  // Expected children in listEl:
  // [0] .trick-columns-header
  // [1] .trick-row (#1)
  // [2] .trick-condition-banner ("when S wins")
  // [3] .trick-condition-banner ("if W did not discard on S")
  // [4] .trick-condition-banner ("if E discarded on S")
  // [5] .trick-row (#2)
  // [6] .trick-condition-banner ("if W wins the DH")
  const listClasses = listEl.children.map(ch => ch.className.split(/\s+/)[0]);
  assert(JSON.stringify(listClasses) === JSON.stringify([
    "trick-columns-header",
    "trick-row",
    "trick-condition-banner",
    "trick-condition-banner",
    "trick-condition-banner",
    "trick-row",
    "trick-condition-banner"
  ]), "Condition banners appear in exact positions above #2 and trailing after #2: " + JSON.stringify(listClasses));
  assert(JSON.stringify(getBannerTexts(listEl)) === JSON.stringify([
    "when S wins",
    "if W did not discard on S",
    "if E discarded on S",
    "if W wins the DH"
  ]), "All multi-condition banners formatted cleanly: " + JSON.stringify(getBannerTexts(listEl)));

  // Verify clicking Trick #2 row selects trickNum=2 (not offset by 3 preceding condition banners!)
  const renderedTrickRows = walkEls(listEl, el => hasClass(el, "trick-row"));
  assert(renderedTrickRows.length === 2, "Exactly 2 selectable trick rows");
  renderedTrickRows[1].click();
  const stateAfterClick = vm.runInContext("({ inspected: currentInspectedState, proposal: activeProposalContext })", sb2);
  assert(stateAfterClick.inspected.selectedTrickNum === 2,
         "Clicking 2nd trick row selects trick #2 despite banners");
  assert(stateAfterClick.proposal && stateAfterClick.proposal.trickNum === 2 &&
         stateAfterClick.proposal.selectedIdx === 1,
         "Propose Trick context aligns with trick #2");
  assert(hasClass(renderedTrickRows[0], "trick-row-past") &&
         hasClass(renderedTrickRows[1], "trick-row-selected"),
         "Trick row highlight classes align strictly with trick rows");

  // Verify PDF parity across every node in multiTree
  const allMultiNodes = [
    multiTree,
    multiTree.children[0],
    multiTree.children[0].children[0],
    t2Node,
    failLeaf
  ];
  for (const n of allMultiNodes) {
    const modelData = sb2.buildInspectorPathModel(n, { allowTracedBoard: false });
    const pdfData = sb2.computeInspectorDataForNode(n);
    assert(JSON.stringify(pdfData.trickRows.map(r => ({
             trickNum: r.trickNum,
             leadSeatName: r.leadSeatName,
             winnerSeat: r.winnerSeat,
             condition: r.condition,
             cards: r.cards.map(c => c.displayStr)
           }))) ===
           JSON.stringify(modelData.trickRows.map(r => ({
             trickNum: r.trickNum,
             leadSeatName: r.leadSeatName,
             winnerSeat: r.winnerSeat,
             condition: r.condition,
             cards: r.cards.map(c => c.displayStr)
           }))),
           "PDF trickRows parity on node " + n.id);
    assert(JSON.stringify(pdfData.pathConditions.map(p => ({ trickNum: p.trickNum, condition: p.condition }))) ===
           JSON.stringify(modelData.pathConditions.map(p => ({ trickNum: p.trickNum, condition: p.condition }))),
           "PDF pathConditions parity on node " + n.id);
    assert(JSON.stringify(pdfData.trailingConditions.map(t => t.text)) ===
           JSON.stringify(modelData.trailingConditions.map(t => t.text)),
           "PDF trailingConditions parity on node " + n.id);
  }

  // Verify tracing a specific deal uses concrete deal cards while keeping branch condition banners
  vm.runInContext(
    "activeTracedBoardId = 0; activeTracedDeal = { board_id: 0, succeeded: true, N: \"S A87;\", E: \"S 42;\", S: \"S KQ6;\", W: \"S J3;\" };",
    sb2
  );
  sb2.showNodeInspector(t2Node);
  const tracedRows = walkEls(getEl2("inspectorContent"), el => hasClass(el, "trick-row"));
  // South (2) leads S6, West (3) plays SJ, North (0) plays SA, East (1) plays S4 -> N/E/S/W columns:
  assert(JSON.stringify(getChipTexts(tracedRows[1])) === JSON.stringify(["♠A", "♠4", "♠6", "♠J"]),
         "Traced board shows concrete deal cards on Trick #2: " + JSON.stringify(getChipTexts(tracedRows[1])));
  assert(JSON.stringify(getBannerTexts(getEl2("inspectorContent"))) === JSON.stringify([
    "when S wins",
    "if W did not discard on S",
    "if E discarded on S"
  ]), "Traced board preserves condition banners");
  vm.runInContext("activeTracedBoardId = null; activeTracedDeal = null;", sb2);

  // Verify end-to-end PDF page & binary stream generation with condition banners and diff highlighting
  vm.runInContext(
    "currentTreeData = null; currentCenteredNode = null;",
    sb2
  );
  sb2.window._testMultiTree = multiTree;
  vm.runInContext(
    "currentTreeData = window._testMultiTree; currentSolveData = { leader: \"NORTH\", trump: \"SPADES\", total_boards: 20, covered_boards: 18, success_boards: 18, failure_boards: 2, tree: window._testMultiTree };",
    sb2
  );
  const pdfPages = sb2.generateAnalysisPdfPages();
  assert(Array.isArray(pdfPages) && pdfPages.length >= 2,
         "generateAnalysisPdfPages produces summary + branch snapshot pages");
  const pdfBytes = sb2.buildPdfFromPageCanvases(pdfPages);
  const pdfStr = Buffer.from(pdfBytes).toString("latin1");
  assert(pdfStr.includes("%PDF-1.4") && pdfStr.includes("if W wins the DH"),
         "Generated PDF stream contains formatted branch condition banner");

  // 7d. Verify all 5 presets with cur_trick render concrete opening leads in Trick 1 chips
  // and record resolved opening leads + formatted conditions in feedback snapshots
  const presetsJson = JSON.parse(fs.readFileSync(
    process.cwd().endsWith("/build") ? "../web/presets.json" : "web/presets.json",
    "utf8"
  ));
  const curTrickExpectations = [
    ["mollo_6s", "♦Q", 1, "(D_) D2 (DA) HQ"],
    ["hand_8_261014", "♣J", 3, "(C_) CQ (__) C5"],
    ["hand_6_261014", "♥A", 1, "(HX) H3 (H_) H5"],
    ["7s_1021", "♠9", 1, "(S_) SJ (S_) S7"],
    ["hand_15_261028", "♠2", 1, "(Sx) S8 (__) H6"]
  ];
  for (const [presetKey, expectedChip, leadSeatIdx, generalizedTrick1] of curTrickExpectations) {
    const p = presetsJson[presetKey];
    assert(p && Array.isArray(p.cur_trick) && p.cur_trick.length === 1,
           "Preset exists with cur_trick: " + presetKey);
    getEl2("trumpSelect").value = p.trump;
    getEl2("leaderSelect").value = p.leader;
    getEl2("inputNorth").value = p.north || "";
    getEl2("inputEast").value = p.east || "";
    getEl2("inputSouth").value = p.south || "";
    getEl2("inputWest").value = p.west || "";
    getEl2("inputUnknownCards").value = p.unknown_cards || "";
    vm.runInContext(
      "presetCurTrick = " + JSON.stringify(p.cur_trick) + "; " +
      "currentSolveData = { leader: " + JSON.stringify(p.leader) + ", trump: " + JSON.stringify(p.trump) + ", total_boards: 30 };",
      sb2
    );
    const presetRoot = {
      id: "pr_" + presetKey,
      type: "action",
      leader: leadSeatIdx,
      label: "#1: " + generalizedTrick1,
      trick: generalizedTrick1,
      children: [
        {
          id: "pr_c_" + presetKey,
          type: "outcome",
          condition: "when N wins",
          label: "Hand Succeeded",
          children: []
        }
      ]
    };
    sb2.attachParentPointers(presetRoot);
    const presetLeaf = presetRoot.children[0];
    sb2.showNodeInspector(presetLeaf);

    const t1Row = walkEls(getEl2("inspectorContent"), el => hasClass(el, "trick-row"))[0];
    const chipTexts = getChipTexts(t1Row);
    assert(chipTexts[leadSeatIdx] === expectedChip,
           `Preset ${presetKey} Trick 1 leader chip expected ${expectedChip}, got ${chipTexts[leadSeatIdx]} (${JSON.stringify(chipTexts)})`);

    const pdfPresetData = sb2.computeInspectorDataForNode(presetLeaf);
    const pdfLeaderCard = pdfPresetData.trickRows[0].cards.find(c => c.seatIdx === leadSeatIdx);
    assert(pdfLeaderCard && pdfLeaderCard.displayStr === expectedChip,
           `PDF preset ${presetKey} Trick 1 leader card expected ${expectedChip}, got ${pdfLeaderCard && pdfLeaderCard.displayStr}`);

    vm.runInContext("currentTreeData = " + JSON.stringify({ id: "r", label: "Root", children: [] }) + "; currentCenteredNode = null;", sb2);
    const fbSnap = sb2.collectFeedbackExplorerSnapshot();
    const expectedCode = p.cur_trick[0];
    const seatLetter = ["N", "E", "S", "W"][leadSeatIdx];
    assert(fbSnap.line_explorer.trick_line[0].includes(`${seatLetter}:${expectedCode}`),
           `Feedback snapshot records resolved opening lead ${seatLetter}:${expectedCode} for ${presetKey}: ${JSON.stringify(fbSnap.line_explorer.trick_line)}`);
    assert(fbSnap.line_explorer.trick_line.includes("[when N wins]") &&
           JSON.stringify(fbSnap.line_explorer.path_conditions) === JSON.stringify(["when N wins"]),
           `Feedback snapshot records formatted branch conditions for ${presetKey}: ${JSON.stringify(fbSnap.line_explorer)}`);
  }
}
)NODE"), 0);
}

TEST(ServerTest, PhotoScannerConsolidatedHelpersInNodeVm) {
  EXPECT_EQ(RunNodeVmScript(R"NODE(
const assert = require("assert");

function paintRect(data, w, x0, y0, rw, rh, r, g, b) {
  for (let y = y0; y < y0 + rh; y++) {
    for (let x = x0; x < x0 + rw; x++) {
      const p = (y * w + x) * 4;
      data[p] = r; data[p + 1] = g; data[p + 2] = b; data[p + 3] = 255;
    }
  }
}

function makeSingleBoardImage(w, h, useRedInk) {
  const data = new Uint8ClampedArray(w * h * 4).fill(255);
  for (const [hx, hy] of [[160, 20], [24, 96], [290, 96], [160, 172]]) {
    paintRect(data, w, hx, hy, 8, 8, 20, 20, 20);
    paintRect(data, w, hx, hy + 16, 8, 8, useRedInk ? 210 : 20, 20, 20);
    paintRect(data, w, hx, hy + 32, 8, 8, useRedInk ? 210 : 20, 20, 20);
    paintRect(data, w, hx, hy + 48, 8, 8, 20, 20, 20);
    paintRect(data, w, hx + 14, hy - 1, 7, 10, 20, 20, 20);
  }
  return { width: w, height: h, data };
}

function makeMultiBoardSheetImage() {
  const w = 2400, h = 1400; // scale = 2
  const data = new Uint8ClampedArray(w * h * 4).fill(255);
  for (const [bx, by] of [[80, 80], [750, 80], [80, 620], [750, 620]]) {
    for (const [ox, oy] of [[200, 40], [50, 160], [350, 160], [200, 280]]) {
      paintRect(data, w, bx + ox, by + oy, 12, 12, 220, 25, 25);
      paintRect(data, w, bx + ox, by + oy + 24, 12, 12, 220, 25, 25);
    }
  }
  return { width: w, height: h, data };
}

(async () => {
  const scannerSrc = fs.readFileSync(staticDir + "/photo_scanner.js", "utf8");

  // 1. Standalone execution in Node vm (only photo_scanner.js loaded)
  const { sb: standalone, getEl: getStandaloneEl } = createDomSandbox();
  vm.runInContext(scannerSrc, standalone);
  assert.strictEqual(typeof standalone.openPhotoScanModalWithPdfFile, "function");

  const colorRes = standalone.recognizeBoardFromImageData(makeSingleBoardImage(420, 260, true));
  assert(colorRes && colorRes.anchors && colorRes.anchors.N && colorRes.anchors.S);
  const bwRes = standalone.recognizeBoardFromImageData(makeSingleBoardImage(420, 260, false));
  assert(bwRes && bwRes.anchors && bwRes.anchors.W && bwRes.anchors.E);

  const detectedQuads = standalone.detectAllBoardsInImageData(makeMultiBoardSheetImage());
  assert.strictEqual(detectedQuads.length, 4);
  assert(detectedQuads[0].x < detectedQuads[1].x && detectedQuads[0].y < detectedQuads[2].y);

  assert.strictEqual(
    standalone.formatScannerSuitMap({ S: ["2", "A", "K"], H: [], D: ["T"], C: [] }, false),
    "S 2AK; H -; D T; C -;"
  );
  assert.strictEqual(
    standalone.formatScannerSuitMap({ S: ["2", "A", "K"], H: [], D: ["T"], C: [] }, true),
    "S AK2; H -; D T; C -;"
  );
  const pbnBoards = standalone.parsePbnBoardsFromText([
    '[Board "5"]',
    '[Dealer "N"]',
    '[Deal "N:2QKA.-.1098.765432 T98.AKQJT.7654.A J765.987654.AK.K 43.32.QJ32.QJT98"]'
  ].join("\n"));
  assert.strictEqual(pbnBoards.length, 1);
  assert(pbnBoards[0].hands.N.startsWith("S 2QKA; H -; D T98;"));

  const linBoards = standalone.parseLinBoardsFromText(
    "qx|o5|md|3S2QKAHDT98C765432,ST98HAKQJTD7654CA,SJ765H987654DAKCK,|sv|n|"
  );
  assert.strictEqual(linBoards.length, 1);
  assert.strictEqual(linBoards[0].dealer, "N");
  assert(linBoards[0].hands.S.startsWith("S AKQ2; H -; D T98;"));

  const pdfBytes = new TextEncoder().encode('%PDF-1.4\n[Board "2"]\n[Deal "E:AKQJT98765432... .AKQJT98765432.. ..AKQJT98765432. ...AKQJT98765432"]\n');
  const pdfExtracted = await standalone.extractPbnBoardsFromPdfBuffer(pdfBytes.buffer);
  assert.strictEqual(pdfExtracted.length, 1);
  assert.strictEqual(pdfExtracted[0].board, "2");

  assert.strictEqual(standalone.strainToTrumpCode("SPADES"), "S");
  assert.strictEqual(standalone.strainToTrumpCode("NOTRUMP"), "NT");
  assert.strictEqual(standalone.strainToTrumpCode(""), "NT");

  // Zero-arg getTrumpCode sandbox stub must not override strainToTrumpCode
  const { sb: stubSandbox } = createDomSandbox({ getTrumpCode: () => "S" });
  vm.runInContext(scannerSrc, stubSandbox);
  assert.strictEqual(stubSandbox.strainToTrumpCode("HEARTS"), "H");
  assert.strictEqual(stubSandbox.strainToTrumpCode(""), "NT");

  assert.strictEqual(standalone.normalizeModalSuitToken(" 1♠ "), "1S");
  assert.strictEqual(standalone.normalizeCallToken("3nt"), "3NT");
  assert.strictEqual(standalone.normalizeCallToken("dbl"), "X");
  assert.deepStrictEqual(
    JSON.parse(JSON.stringify(standalone.parseModalSingleCardToken("10♥"))),
    { suit: "H", rank: "T", code: "HT" }
  );
  getStandaloneEl("scanBiddingInput").value = "P 1♠ X XX";
  const roundCalls = standalone.parseModalFirstRoundCalls();
  assert.strictEqual(roundCalls.error, null);
  assert.strictEqual(roundCalls.calls.length, 4);
  assert.strictEqual(standalone.getModalSeatRoleInfo("E").getRoleLabel(1), "Declarer");
  assert.strictEqual(standalone.getModalSeatRoleInfo("E").getRoleLabel(2), "LHO");

  // 2. Multi-script execution (app.js + deal_svg.js + analysis_tabs.js + photo_scanner.js + decision_tree.js)
  const { sb: full, getEl: getFullEl } = createDomSandbox({
    emitSentryMetricDistribution() {}, emitSentryMetricCount() {}, reportRuntimeErrorToSentry() {}
  });
  for (const script of ["app.js", "deal_svg.js", "analysis_tabs.js", "photo_scanner.js", "decision_tree.js"]) {
    vm.runInContext(fs.readFileSync(staticDir + "/" + script, "utf8"), full);
  }

  let suitDelegated = false;
  const origFormatSuits = full.formatSuitsToHandStr;
  full.formatSuitsToHandStr = (m, u) => { suitDelegated = true; return origFormatSuits(m, u); };
  assert.strictEqual(
    full.formatScannerSuitMap({ S: ["A", "K"], H: [], D: [], C: [] }, false),
    "S AK; H -; D -; C -;"
  );
  assert(suitDelegated);

  assert(full.getTrumpCode.length >= 1);
  getFullEl("trumpSelect").value = "CLUBS";
  assert.strictEqual(full.getTrumpCode(), "C");
  getFullEl("trumpSelect").value = "";
  assert.strictEqual(full.getTrumpCode(), "S");
  assert.strictEqual(full.getTrumpCode("DIAMONDS", "NT"), "D");
  assert.strictEqual(full.strainToTrumpCode(""), "NT");
  assert.strictEqual(full.strainToTrumpCode("HEARTS"), "H");

  // Stale currentSolveData.declarer_seat must not override getModalSeatRoleInfo
  vm.runInContext('currentSolveData = { declarer_seat: "W" }; currentDeclarerSeat = "S";', full);
  const fullRole = full.getModalSeatRoleInfo();
  assert.strictEqual(fullRole.declSeat, "S");
  assert.strictEqual(fullRole.lhoSeat, "W");
  assert.strictEqual(fullRole.dummySeat, "N");
  assert.strictEqual(fullRole.rhoSeat, "E");
  assert.strictEqual(fullRole.getRoleLabel(2), "Declarer");
  assert.strictEqual(fullRole.getRoleLabel(3), "LHO");

  // bindModalTokenControls undo/clear wiring
  getFullEl("scanBiddingInput").value = "1C 1H X";
  await getFullEl("scanUndoBidBtn").trigger("click");
  assert.strictEqual(getFullEl("scanBiddingInput").value, "1C 1H");
  await getFullEl("scanClearBidsBtn").trigger("click");
  assert.strictEqual(getFullEl("scanBiddingInput").value, "");

  getFullEl("scanInitialCardsInput").value = "SA SK";
  await getFullEl("scanUndoCardBtn").trigger("click");
  assert.strictEqual(getFullEl("scanInitialCardsInput").value, "SA");
  await getFullEl("scanClearCardsBtn").trigger("click");
  assert.strictEqual(getFullEl("scanInitialCardsInput").value, "");

  // applyDetectedBoardSelection flag behavior across all 4 modal contexts
  const pbnHands = pbnBoards[0].hands;
  vm.runInContext(`
    scanSourceCanvas = document.createElement("canvas");
    scanSourceCanvas.width = 1000;
    scanSourceCanvas.height = 800;
    detectedBoardBoxes = [
      { x: 10, y: 20, w: 300, h: 200, boardLabel: "11", pbnHands: ${JSON.stringify(pbnHands)}, pbnDealer: "N" },
      { x: 340, y: 20, w: 300, h: 200, boardLabel: "12", pbnHands: ${JSON.stringify(pbnHands)}, pbnDealer: "E" }
    ];
    lastSelectedBoardLabel = "99";
    activeDetectedBoardIdx = -1;
  `, full);

  full.applyDetectedBoardSelection(0, { clearInputsOnSwitch: false, updateLabel: false, viewMode: "fit-and-zoom" });
  assert.strictEqual(vm.runInContext("lastSelectedBoardLabel", full), "99");
  assert.strictEqual(vm.runInContext("activeDetectedBoardIdx", full), 0);

  getFullEl("scanBiddingInput").value = "1S";
  getFullEl("scanInitialCardsInput").value = "HA";
  full.applyDetectedBoardSelection(1, { clearInputsOnSwitch: true, updateLabel: true, viewMode: "zoom" });
  assert.strictEqual(getFullEl("scanBiddingInput").value, "");
  assert.strictEqual(getFullEl("scanInitialCardsInput").value, "");
  assert.strictEqual(vm.runInContext("lastSelectedBoardLabel", full), "12");
  const zoomAfterPill = vm.runInContext("cropViewZoom", full);

  vm.runInContext("cropViewZoom = 2.75; cropViewOffsetX = -45;", full);
  full.applyDetectedBoardSelection(0, { clearInputsOnSwitch: true, updateLabel: true, viewMode: "none" });
  assert.strictEqual(vm.runInContext("cropViewZoom", full), 2.75);
  assert.strictEqual(vm.runInContext("cropViewOffsetX", full), -45);
  assert.strictEqual(vm.runInContext("lastSelectedBoardLabel", full), "11");
  assert.notStrictEqual(zoomAfterPill, 2.75);

  vm.runInContext("detectedBoardBoxes = [];", full);
  full.applyDetectedBoardSelection(-1, {
    clearInputsOnSwitch: false, updateLabel: true, fallbackToPaddedCanvas: true, viewMode: "fit-and-zoom"
  });
  const emptyFallback = JSON.parse(vm.runInContext(
    "JSON.stringify({ idx: activeDetectedBoardIdx, label: lastSelectedBoardLabel, box: cropBox })", full
  ));
  assert.strictEqual(emptyFallback.idx, -1);
  assert.strictEqual(emptyFallback.label, "1");
  assert.deepStrictEqual(emptyFallback.box, { x: 60, y: 48, w: 880, h: 704 });
})().catch((err) => {
  console.error(err);
  process.exit(1);
});
)NODE"), 0);
}

TEST(ServerTest, SolveJsonFinalistOutOfSampleEval) {
  nlohmann::json req = {
      {"hands",
       {{"N", "S 532; H T7; D T32; C 6;"},
        {"E", ""},
        {"S", "S K9; H -; D A854; C AKJ;"},
        {"W", ""}}},
      {"unknown_cards", "S AJTQ64 D KQJ976 C T43Q98"},
      {"trump", "HEARTS"},
      {"leader", "NORTH"},
      {"min_tricks", 6},
      {"num_iters", 100},
      {"num_threads", 4},
      {"eval_iters", 500},
      {"eval_seed", 987654321}};

  WebServer ws;
  std::string body = ws.SolveJson(req.dump());
  nlohmann::json res = nlohmann::json::parse(body);
  ASSERT_TRUE(res["success"].get<bool>()) << body;
  EXPECT_EQ(res["total_boards"].get<int>(), 100);
  ASSERT_TRUE(res.contains("eval_total_boards")) << body;
  EXPECT_EQ(res["eval_total_boards"].get<int>(), 500);
  ASSERT_TRUE(res.contains("eval_success_boards"));
  ASSERT_TRUE(res.contains("eval_failure_boards"));
  EXPECT_EQ(res["eval_success_boards"].get<int>() +
                res["eval_failure_boards"].get<int>(),
            500);
  ASSERT_TRUE(res.contains("eval_ms"));
  EXPECT_GE(res["eval_ms"].get<double>(), 0.0);

  ASSERT_TRUE(res.contains("lines"));
  ASSERT_GE(res["lines"].size(), 2u);
  EXPECT_LE(res["lines"].size(), 3u);
  EXPECT_EQ(res["lines"][0]["eval_covered_boards"].get<int>(),
            res["eval_success_boards"].get<int>());
  std::vector<std::set<int>> cov_sets(res["lines"].size());
  for (size_t i = 0; i < res["lines"].size(); ++i) {
    EXPECT_EQ(res["lines"][i]["eval_total_boards"].get<int>(), 500);
    for (int bid : res["lines"][i]["covered_board_ids"]) {
      cov_sets[i].insert(bid);
    }
    if (i > 0) {
      EXPECT_LE(res["lines"][i]["eval_covered_boards"].get<int>(),
                res["lines"][i - 1]["eval_covered_boards"].get<int>());
    }
    for (size_t j = 0; j < i; ++j) {
      std::vector<int> sym_diff;
      std::set_symmetric_difference(cov_sets[i].begin(), cov_sets[i].end(),
                                    cov_sets[j].begin(), cov_sets[j].end(),
                                    std::back_inserter(sym_diff));
      EXPECT_GT(sym_diff.size(), 1u);
    }
  }
}

TEST(ServerTest, SolveJsonProgressiveSearch) {
  nlohmann::json req = {
      {"hands",
       {{"N", "S 532; H T7; D T32; C 6;"},
        {"E", ""},
        {"S", "S K9; H -; D A854; C AKJ;"},
        {"W", ""}}},
      {"unknown_cards", "S AJTQ64 D KQJ976 C T43Q98"},
      {"trump", "HEARTS"},
      {"leader", "NORTH"},
      {"min_tricks", 6},
      {"num_iters", 50},
      {"num_threads", 4},
      {"progressive_stage1_deals", 20},
      {"eval_iters", 400},
      {"eval_seed", 123456789}};

  WebServer ws;
  std::string body = ws.SolveJson(req.dump());
  nlohmann::json res = nlohmann::json::parse(body);
  ASSERT_TRUE(res["success"].get<bool>()) << body;
  EXPECT_EQ(res["total_boards"].get<int>(), 50);
  EXPECT_GT(res["covered_boards"].get<int>(), 0);
  ASSERT_TRUE(res.contains("eval_total_boards")) << body;
  EXPECT_EQ(res["eval_total_boards"].get<int>(), 400);
  ASSERT_TRUE(res.contains("lines"));
  EXPECT_GE(res["lines"].size(), 2u);

  req["progressive"] = false;
  std::string body_off = ws.SolveJson(req.dump());
  nlohmann::json res_off = nlohmann::json::parse(body_off);
  ASSERT_TRUE(res_off["success"].get<bool>()) << body_off;
  EXPECT_EQ(res_off["total_boards"].get<int>(), 50);
  EXPECT_GT(res_off["covered_boards"].get<int>(), 0);
}

TEST(ServerTest, BrandedFeedbackSentryReleasesAndStorageKeys) {
  EXPECT_EQ(RunNodeVmScript(R"NODE(
(async () => {
  const assert = (cond, msg) => {
    if (!cond) {
      console.error("Assertion failed:", msg);
      process.exit(1);
    }
  };

  function makeStorage(initial = {}) {
    const map = new Map(Object.entries(initial));
    return {
      map,
      getItem: (k) => (map.has(k) ? map.get(k) : null),
      setItem: (k, v) => map.set(k, String(v)),
      removeItem: (k) => map.delete(k)
    };
  }

  const makeEl = (id = "") => createMockElement(id, { initialClasses: ["hidden"] });

  // 1. Test telemetry_and_help.js unstamped ('dev') + legacy storage fallbacks
  const telemetrySrc = fs.readFileSync(
    staticDir + "/telemetry_and_help.js", "utf8"
  );
  const els = {};
  const getEl = (id) => {
    if (!els[id]) els[id] = makeEl(id);
    return els[id];
  };
  const legacyUuid = "11223344556677889900aabbccddeeff";
  const localStore = makeStorage({
    bridge_anon_user_id: legacyUuid,
    bridge_feedback_name: "Legacy Player",
    bridge_feedback_email: "legacy@example.com"
  });
  let sentryInitOpts = null;
  const envelopes = [];
  let failDirectFetch = false;

  const sandbox = {
    console,
    setTimeout: (fn) => { fn(); return 0; },
    clearTimeout: () => {},
    localStorage: localStore,
    fetch: async (url, opts) => {
      envelopes.push({ url, body: opts && opts.body });
      if (failDirectFetch && String(url).includes("sentry.io")) {
        throw new Error("Blocked by content blocker");
      }
      return {
        ok: true,
        status: 200,
        json: async () => ({ ok: true }),
        text: async () => "ok"
      };
    },
    window: {
      location: { hostname: "localhost", href: "http://localhost:8080/" },
      crypto: { randomUUID: () => "abcdef01-2345-6789-abcd-ef0123456789" },
      addEventListener: () => {},
      Sentry: {
        init: (opts) => { sentryInitOpts = opts; },
        setUser: () => {},
        setAttributes: () => {},
        metrics: { count: () => {}, distribution: () => {}, gauge: () => {} }
      }
    },
    document: { getElementById: getEl },
    presetSelect: Object.assign(makeEl("presetSelect"), { value: "finesse", selectedIndex: -1, options: [] }),
    PRESETS: { finesse: { name: "Simple Finesse (Spades)" } },
    sessionCustomHands: [],
    loadedHandSource: null,
    inputNorth: Object.assign(makeEl("inputNorth"), { value: "S AQ;" }),
    inputEast: makeEl("inputEast"),
    inputSouth: Object.assign(makeEl("inputSouth"), { value: "S 87;" }),
    inputWest: makeEl("inputWest"),
    inputUnknownCards: makeEl("inputUnknownCards"),
    trumpSelect: Object.assign(makeEl("trumpSelect"), { value: "SPADES" }),
    leaderSelect: Object.assign(makeEl("leaderSelect"), { value: "NORTH" }),
    targetTricks: Object.assign(makeEl("targetTricks"), { value: "2" }),
    numIters: Object.assign(makeEl("numIters"), { value: "100" }),
    numTestIters: Object.assign(makeEl("numTestIters"), { value: "10,000" }),
    getActiveInitialCurTrick: () => [],
    activeProposalContext: null,
    importedBiddingReqs: null,
    currentSolveData: null,
    lastStatusErrorText: "Solver failed on test deal",
    lastSolveRequestInfo: null,
    lastSentryErrorEventId: null,
    currentTreeData: null,
    currentCenteredNode: null,
    activeTabName: "tree",
    activeViewMode: "success",
    zoomLevel: 1.0,
    panX: 0,
    panY: 0,
    treeInspectorPanel: makeEl("treeInspectorPanel"),
    activeTracedBoardId: null,
    activeTracedDeal: null,
    currentInspectedState: null,
    proposedAltLines: [],
    selectedCompareLineIndices: new Set(),
    backendMode: "wasm",
    statusFeedbackBtn: getEl("statusFeedbackBtn"),
    statusMessage: getEl("statusMessage")
  };
  vm.createContext(sandbox);
  vm.runInContext(telemetrySrc, sandbox);

  assert(vm.runInContext("APP_NAME", sandbox) === "Bridge High Line", "APP_NAME");
  assert(vm.runInContext("APP_VERSION", sandbox) === "dev", "Unstamped APP_VERSION");
  assert(vm.runInContext("APP_RELEASE", sandbox) === "bridge-high-line@dev", "Unstamped APP_RELEASE");
  assert(sentryInitOpts && sentryInitOpts.release === "bridge-high-line@dev", "Sentry.init release");
  assert(localStore.getItem("bridge_high_line_anon_user_id") === legacyUuid, "Migrates legacy anon user id");

  const transformedEv = sentryInitOpts.beforeSend({ contexts: { browser: { name: "Chrome" } } });
  assert(transformedEv.contexts.app &&
         transformedEv.contexts.app.app_name === "Bridge High Line" &&
         transformedEv.contexts.app.app_version === "dev",
         "beforeSend sets contexts.app");
  assert(transformedEv.contexts.browser.name === "Chrome", "beforeSend preserves existing contexts");

  // Trigger status error report prefill and verify legacy name/email fallback
  await getEl("statusFeedbackBtn").trigger("click");
  assert(getEl("feedbackNameInput").value === "Legacy Player", "Fallback feedback name");
  assert(getEl("feedbackEmailInput").value === "legacy@example.com", "Fallback feedback email");
  const reportText = getEl("feedbackMessageInput").value;
  assert(reportText.startsWith("[Bridge High Line Error Report]\nRelease: bridge-high-line@dev\n"),
         "Branded error report header + release: " + reportText);

  // Submit feedback directly and verify confirmation + new storage keys + envelope
  getEl("feedbackNameInput").value = "Updated Player";
  getEl("feedbackEmailInput").value = "updated@example.com";
  await getEl("feedbackForm").trigger("submit", { preventDefault() {} });
  assert(getEl("feedbackStatusMsg").textContent ===
         "Thank you! Your Bridge High Line feedback has been recorded.",
         "Branded feedback confirmation message");
  assert(localStore.getItem("bridge_high_line_feedback_name") === "Updated Player",
         "Writes bridge_high_line_feedback_name");
  assert(localStore.getItem("bridge_high_line_feedback_email") === "updated@example.com",
         "Writes bridge_high_line_feedback_email");
  assert(envelopes.length === 1, "Direct feedback envelope sent");
  const directLines = envelopes[0].body.trim().split("\n");
  const directPayload = JSON.parse(directLines[2]);
  assert(directPayload.release === "bridge-high-line@dev", "Direct feedback release");
  assert(directPayload.contexts.app.app_name === "Bridge High Line" &&
         directPayload.contexts.app.app_version === "dev",
         "Direct feedback contexts.app");

  // Submit feedback via tunnel fallback and verify tunnel envelope
  failDirectFetch = true;
  getEl("feedbackMessageInput").value = "Tunnel test";
  await getEl("feedbackForm").trigger("submit", { preventDefault() {} });
  assert(envelopes.length === 3, "Direct attempt + tunnel fallback sent");
  const tunnelLines = envelopes[2].body.trim().split("\n");
  const tunnelPayload = JSON.parse(tunnelLines[2]);
  assert(tunnelPayload.release === "bridge-high-line@dev", "Tunnel feedback release");
  assert(tunnelPayload.tags.delivery_path === "tunnel", "Tunnel delivery_path tag");
  assert(tunnelPayload.contexts.app.app_name === "Bridge High Line" &&
         tunnelPayload.contexts.app.app_version === "dev",
         "Tunnel feedback contexts.app");

  // 2. Test stamped telemetry_and_help.js
  const stampedSandbox = { ...sandbox, window: { ...sandbox.window, Sentry: null } };
  vm.createContext(stampedSandbox);
  vm.runInContext(
    telemetrySrc.replace("__BRIDGE_HIGH_LINE_VERSION__", "a1b2c3d4"),
    stampedSandbox
  );
  assert(vm.runInContext("APP_VERSION", stampedSandbox) === "a1b2c3d4", "Stamped APP_VERSION");
  assert(vm.runInContext("APP_RELEASE", stampedSandbox) === "bridge-high-line@a1b2c3d4",
         "Stamped APP_RELEASE");

  // 3. Test solver_api.js COI sessionStorage migration, clearing, and blocked storage
  const solverApiSrc = fs.readFileSync(staticDir + "/solver_api.js", "utf8");
  const runCoiScenario = async ({ isolated, sessionStore }) => {
    let reloads = 0;
    const coiSandbox = {
      console,
      setTimeout: (fn) => { fn(); return 0; },
      navigator: {
        hardwareConcurrency: 4,
        serviceWorker: {
          controller: {},
          register: async () => ({ active: true }),
          addEventListener: () => {}
        }
      },
      window: {
        crossOriginIsolated: isolated,
        isSecureContext: true,
        location: { reload: () => { reloads++; } }
      },
      sessionStorage: sessionStore,
      SharedArrayBuffer: isolated ? ArrayBuffer : undefined,
      document: { getElementById: () => null }
    };
    vm.createContext(coiSandbox);
    vm.runInContext(solverApiSrc, coiSandbox);
    await coiSandbox.ensureCrossOriginIsolation();
    return reloads;
  };

  const isolatedStore = makeStorage({
    bridge_coi_reloaded: "1",
    bridge_high_line_coi_reloaded: "1"
  });
  assert((await runCoiScenario({ isolated: true, sessionStore: isolatedStore })) === 0,
         "Isolated does not reload");
  assert(isolatedStore.getItem("bridge_coi_reloaded") === null &&
         isolatedStore.getItem("bridge_high_line_coi_reloaded") === null,
         "Isolated clears both legacy and new COI keys");

  const upgradeStore = makeStorage({ bridge_coi_reloaded: "1" });
  assert((await runCoiScenario({ isolated: false, sessionStore: upgradeStore })) === 0,
         "Legacy bridge_coi_reloaded prevents extra reload across upgrade");
  assert(upgradeStore.getItem("bridge_coi_reloaded") === null &&
         upgradeStore.getItem("bridge_high_line_coi_reloaded") === "1",
         "Upgrade migrates to bridge_high_line_coi_reloaded and clears legacy");

  const freshStore = makeStorage({});
  assert((await runCoiScenario({ isolated: false, sessionStore: freshStore })) === 1,
         "Fresh non-isolated session reloads once");
  assert(freshStore.getItem("bridge_high_line_coi_reloaded") === "1",
         "Fresh reload sets bridge_high_line_coi_reloaded");

  const blockedStore = {
    getItem: () => { throw new Error("SecurityError"); },
    setItem: () => { throw new Error("SecurityError"); },
    removeItem: () => { throw new Error("SecurityError"); }
  };
  assert((await runCoiScenario({ isolated: false, sessionStore: blockedStore })) === 0,
         "Blocked sessionStorage does not throw or loop reloads");

  // 4. Test app.js panel width legacy fallback read and bridge_high_line_* write
  const appSrc = fs.readFileSync(staticDir + "/app.js", "utf8");
  const panelStore = makeStorage({ bridge_deal_setup_panel_width: "42%" });
  const { sb: appSandbox, getEl: getAppEl } = createDomSandbox({
    setTimeout: () => 0,
    clearTimeout: () => {},
    setInterval: () => 0,
    clearInterval: () => {},
    localStorage: panelStore,
    Event: class { constructor(t) { this.type = t; } },
    updateDealSvg: () => {},
    updateProposeLineBarUI: () => {},
    updateLeadStat: () => {},
    parseHandToSuits: () => ({ S: "-", H: "-", D: "-", C: "-" }),
    countHandCards: () => 0,
    getSeatIndex: () => 0,
    getSeatName: () => "N",
    getTrumpCode: () => "S",
    extractTrickString: () => "",
    tokenizeTrick: () => []
  }, { initialClasses: ["hidden"] });
  getAppEl("gridContainer").getBoundingClientRect = () => ({ width: 1000, height: 600 });
  getAppEl("dealSetupPanel").getBoundingClientRect = () => ({ width: 420, height: 600 });
  getAppEl("panelResizer").getBoundingClientRect = () => ({ width: 14, height: 600 });
  vm.runInContext(appSrc, appSandbox);
  assert(getAppEl("dealSetupPanel").style.width === "42%",
         "Panel width restored from legacy bridge_deal_setup_panel_width");
  await getAppEl("panelResizer").trigger("keydown", {
    key: "ArrowRight",
    shiftKey: false,
    preventDefault() {}
  });
  assert(panelStore.getItem("bridge_high_line_deal_setup_panel_width") === "43.5%",
         "Resizing writes bridge_high_line_deal_setup_panel_width");

  // 8. Test extracted app.js stage helpers: parseAndApplyDealText,
  // updateViewMode, handleMainSolveClick, reconstructContinuationState,
  // and handleComputeContinuationClick.
  function makeStageEl(id = "") {
    return {
      id,
      value: "",
      disabled: false,
      checked: true,
      textContent: "",
      _innerHTML: "",
      get innerHTML() { return this._innerHTML; },
      set innerHTML(v) {
        this._innerHTML = String(v);
        if (v === "") this.children = [];
      },
      className: "",
      style: { setProperty() {} },
      dataset: {},
      children: [],
      classList: {
        _set: new Set(),
        add(...c) { c.forEach(x => this._set.add(x)); },
        remove(...c) { c.forEach(x => this._set.delete(x)); },
        toggle(c, force) {
          if (force === undefined) {
            if (this._set.has(c)) this._set.delete(c); else this._set.add(c);
          } else if (force) this._set.add(c); else this._set.delete(c);
        },
        contains(c) { return this._set.has(c); }
      },
      appendChild(ch) { this.children.push(ch); return ch; },
      addEventListener() {},
      setAttribute() {},
      getAttribute() { return null; },
      getBoundingClientRect() { return { width: 500, height: 500 }; },
      querySelector(sel) {
        if (sel === "tbody") {
          if (!this._tbody) this._tbody = makeStageEl("tbody");
          return this._tbody;
        }
        return makeStageEl(sel);
      },
      querySelectorAll() { return []; }
    };
  }
  const stageEls = {};
  const getStageEl = (id) => {
    if (!stageEls[id]) stageEls[id] = makeStageEl(id);
    return stageEls[id];
  };
  const stageSandbox = {
    console,
    setTimeout,
    clearTimeout,
    setInterval,
    clearInterval,
    AbortController,
    performance: { now: () => 1000 },
    window: {
      location: { search: "", hash: "" },
      addEventListener() {},
      dispatchEvent() {}
    },
    localStorage: { getItem: () => null, setItem: () => {} },
    URLSearchParams,
    document: {
      body: makeStageEl("body"),
      getElementById: (id) => getStageEl(id),
      querySelector: () => makeStageEl(),
      querySelectorAll: () => [],
      createElement: (tag) => makeStageEl(tag),
      createElementNS: (ns, tag) => makeStageEl(tag),
      addEventListener: () => {}
    },
    updateDealSvg: () => {},
    updateProposeLineBarUI: () => {},
    updateLeadStat: () => {},
    renderDecisionTree: () => {},
    expandAndInspectNode: () => {},
    parseHandToSuits: (str) => {
      const out = { S: "-", H: "-", D: "-", C: "-" };
      (str || "").split(";").forEach(part => {
        const m = part.trim().match(/^([SHDC])\s+(.+)$/i);
        if (m) out[m[1].toUpperCase()] = m[2].trim();
      });
      return out;
    },
    countHandCards: (str) => {
      const suits = stageSandbox.parseHandToSuits(str);
      let n = 0;
      ["S", "H", "D", "C"].forEach(s => {
        if (suits[s] && suits[s] !== "-") n += suits[s].length;
      });
      return n;
    },
    countUnknownCardsString: (str) => stageSandbox.countHandCards(str),
    clonePlayStates: (ps) => JSON.parse(JSON.stringify(ps || {})),
    tokenizeSuitRanks: (cardsStr) => {
      if (!cardsStr || cardsStr === "-") return [];
      return String(cardsStr).replace(/10/g, "T").replace(/\s+/g, "").split("");
    },
    rankMatchesPattern: (actual, _ps, pat) =>
      String(actual).toUpperCase() === String(pat).toUpperCase(),
    buildSeatSuitTokenList: (_suit, baseTokens) =>
      baseTokens.map(t => ({ token: t, state: "normal" })),
    getSeatIndex: (s) =>
      ({ N: 0, NORTH: 0, E: 1, EAST: 1, S: 2, SOUTH: 2, W: 3, WEST: 3 }[String(s).toUpperCase()] || 0),
    getSeatName: (idx) => ["N", "E", "S", "W"][((idx % 4) + 4) % 4],
    getTrumpCode: () => {
      const t = getStageEl("trumpSelect").value || "SPADES";
      return t === "NOTRUMP" ? "NT" : t[0];
    },
    extractTrickString: () => "",
    tokenizeTrick: () => [],
    getActiveInitialCurTrick: () => [],
    getActivePresetAndHandInfo: () => ({
      preset: "custom",
      preset_name: "Custom",
      hand_label: "Test Hand"
    }),
    backendMode: "server",
    _sentryMetrics: [],
    _sentryErrors: [],
    emitSentryMetricCount: (name, val, attrs) => {
      stageSandbox._sentryMetrics.push({ kind: "count", name, val, attrs });
    },
    emitSentryMetricDistribution: (name, val, unit, attrs) => {
      stageSandbox._sentryMetrics.push({ kind: "dist", name, val, unit, attrs });
    },
    emitSentryMetricGauge: (name, val, unit, attrs) => {
      stageSandbox._sentryMetrics.push({ kind: "gauge", name, val, unit, attrs });
    },
    reportRuntimeErrorToSentry: (err, ctx) => {
      stageSandbox._sentryErrors.push({ err, ctx });
    },
    apiSolveStatus: async () => ({
      ok: true,
      json: async () => ({ status: "Solving iter 1/20...", progress: 0.5 })
    }),
    apiSolve: async () => ({
      ok: true,
      status: 200,
      json: async () => ({ success: false, error: "not mocked" })
    })
  };
  vm.createContext(stageSandbox);
  vm.runInContext(appSrc, stageSandbox);
  vm.runInContext(fs.readFileSync(staticDir + "/deal_svg.js", "utf8"), stageSandbox);
  vm.runInContext(fs.readFileSync(staticDir + "/analysis_tabs.js", "utf8"), stageSandbox);
  vm.runInContext(fs.readFileSync(staticDir + "/decision_tree.js", "utf8"), stageSandbox);

  // 8a. parseAndApplyDealText (key=value with comments + declarer rotation + plain 4-line)
  stageSandbox.parseAndApplyDealText(
    [
      "# Sample bridge deal",
      "north = S AK; H QJ; D -; C -;",
      "east = S 98; H 76; D -; C -; // LHO",
      "south = S 43; H 54; D -; C -;",
      "west = S QJ; H AK; D -; C -;",
      "trump = hearts",
      "leader = W",
      "target = 4",
      "iters = 25",
      "test_iters = 2,500",
      "cur_trick = H2 HA",
      "declarer = S"
    ].join("\n"),
    "sample_deal.txt"
  );
  assert(getStageEl("trumpSelect").value === "HEARTS",
         "parseAndApplyDealText sets trump HEARTS");
  assert(getStageEl("targetTricks").value === 4,
         "parseAndApplyDealText sets targetTricks 4");
  assert(getStageEl("numIters").value === 25,
         "parseAndApplyDealText sets numIters 25");
  assert(getStageEl("numTestIters").value === "2,500",
         "parseAndApplyDealText sets numTestIters 2,500");
  // Declarer=S rotates South into North input
  assert(getStageEl("inputNorth").value === "S 43; H 54; D -; C -;",
         "parseAndApplyDealText rotates declarer S to North");
  assert(getStageEl("inputSouth").value === "S AK; H QJ; D -; C -;",
         "parseAndApplyDealText rotates dummy N to South");

  stageSandbox.parseAndApplyDealText(
    "S AK; H -; D -; C -;\nS QJ; H -; D -; C -;\nS 43; H -; D -; C -;\nS 98; H -; D -; C -;"
  );
  assert(getStageEl("inputNorth").value === "S AK; H -; D -; C -;",
         "parseAndApplyDealText plain 4-line North");
  assert(getStageEl("inputWest").value === "S 98; H -; D -; C -;",
         "parseAndApplyDealText plain 4-line West");

  // 8b. updateViewMode across actual, success, failure, and missing-actual fallback
  const viewData = {
    success: true,
    tricks_won: 4,
    total_boards: 10,
    covered_boards: 7,
    success_boards: 7,
    failure_boards: 3,
    actual_hand: {
      board_id: 0,
      succeeded: true,
      ns_tricks: 4,
      N: "S AK; H -; D -; C -;",
      E: "S QJ; H -; D -; C -;",
      S: "S 43; H -; D -; C -;",
      W: "S 98; H -; D -; C -;"
    },
    sample_hands: [
      { board_id: 1, N: "S AK; H -; D -; C -;", E: "S QJ; H -; D -; C -;", S: "S 43; H -; D -; C -;", W: "S 98; H -; D -; C -;" }
    ],
    failure_sample_hands: [
      { board_id: 2, N: "S AK; H -; D -; C -;", E: "S 98; H -; D -; C -;", S: "S 43; H -; D -; C -;", W: "S QJ; H -; D -; C -;" }
    ]
  };
  vm.runInContext("currentSolveData = " + JSON.stringify(viewData) + ";", stageSandbox);
  stageSandbox.updateViewMode("actual");
  assert(getStageEl("summaryModeBadge").textContent === "Actual Deal (#0)",
         "updateViewMode actual badge");
  assert(getStageEl("sampleHandsModeSub").textContent.includes("MAKES, 4 tricks won by N/S"),
         "updateViewMode actual sub text");
  assert(getStageEl("cardStatActual").classList.contains("active"),
         "updateViewMode actual active card");

  stageSandbox.updateViewMode("success");
  assert(getStageEl("summaryModeBadge").textContent === "Success Deals",
         "updateViewMode success badge");
  assert(getStageEl("sampleHandsModeBadge").textContent === "Covered Deals",
         "updateViewMode success sample badge");
  assert(getStageEl("cardStatSuccess").classList.contains("active"),
         "updateViewMode success active card");

  stageSandbox.updateViewMode("failure");
  assert(getStageEl("summaryModeBadge").textContent === "Failure Deals",
         "updateViewMode failure badge");
  assert(getStageEl("sampleHandsModeBadge").textContent === "Non-Covered (Failed) Deals",
         "updateViewMode failure sample badge");
  assert(getStageEl("cardStatFailure").classList.contains("active"),
         "updateViewMode failure active card");

  vm.runInContext("currentSolveData.actual_hand = null;", stageSandbox);
  stageSandbox.updateViewMode("actual");
  assert(getStageEl("summaryModeBadge").textContent === "Success Deals",
         "updateViewMode actual falls back to success when actual_hand is null");

  // 8c. handleMainSolveClick (payload, requirements, polling, result application, error path)
  getStageEl("inputNorth").value = "S AK; H Q; D -; C -;";
  getStageEl("inputEast").value = "";
  getStageEl("inputSouth").value = "S 43; H 5; D -; C -;";
  getStageEl("inputWest").value = "";
  getStageEl("inputUnknownCards").value = "S QJ98; H AK;";
  getStageEl("trumpSelect").value = "SPADES";
  getStageEl("leaderSelect").value = "NORTH";
  getStageEl("targetTricks").value = "3";
  getStageEl("numIters").value = "10";
  getStageEl("numTestIters").value = "50";
  getStageEl("wHcpLow").value = "10";
  getStageEl("wHcpHigh").value = "15";

  let capturedMainPayload = null;
  let capturedMainSignal = null;
  stageSandbox.apiSolve = async (payload, signal) => {
    capturedMainPayload = payload;
    capturedMainSignal = signal;
    return {
      ok: true,
      status: 200,
      json: async () => ({
        success: true,
        tricks_won: 3,
        total_boards: 10,
        covered_boards: 8,
        success_boards: 8,
        failure_boards: 2,
        solve_ms: 42.0,
        invariant_ms: 1.5,
        best_lead: "SA",
        tree: { id: 0, label: "#1: SA (S8) S3 (S9)", boards: [0, 1], children: [] },
        sample_hands: [],
        failure_sample_hands: []
      })
    };
  };
  await stageSandbox.handleMainSolveClick();
  assert(capturedMainPayload !== null, "handleMainSolveClick invoked apiSolve");
  assert(capturedMainSignal && typeof capturedMainSignal.aborted === "boolean",
         "handleMainSolveClick passed AbortSignal");
  assert(capturedMainPayload.trump === "SPADES" && capturedMainPayload.min_tricks === 3,
         "handleMainSolveClick payload trump and min_tricks");
  assert(capturedMainPayload.requirements &&
         capturedMainPayload.requirements.W &&
         capturedMainPayload.requirements.W.hcp_low === 10 &&
         capturedMainPayload.requirements.W.hcp_high === 15,
         "handleMainSolveClick payload includes West HCP requirements");
  assert(getStageEl("statusBox").className === "status-box status-success",
         "handleMainSolveClick sets success status");
  assert(getStageEl("statTricks").textContent === 3,
         "handleMainSolveClick updates statTricks");
  assert(getStageEl("statSuccess").textContent === "8/10 (80.0%)",
         "handleMainSolveClick updates statSuccess");
  assert(getStageEl("solveBtn").disabled === false,
         "handleMainSolveClick re-enables solveBtn in finally");

  // Error response path
  stageSandbox.apiSolve = async () => ({
    ok: false,
    status: 500,
    json: async () => ({ success: false, error: "mock failure" })
  });
  await stageSandbox.handleMainSolveClick();
  assert(getStageEl("statusBox").className === "status-box status-error",
         "handleMainSolveClick sets error status on solver failure");
  assert(getStageEl("solveBtn").disabled === false,
         "handleMainSolveClick re-enables solveBtn after failure");

  // 8d. reconstructContinuationState & handleComputeContinuationClick
  const partialCtx = {
    trickNum: 1,
    leaderIdx: 0,
    nsTricksBefore: 0,
    prefixTrickRows: [],
    playedStates: null,
    proposedCards: [
      { seatIdx: 0, seatName: "N", suit: "S", rankStr: "A", clickedToken: "A", fromUnknown: false },
      { seatIdx: 1, seatName: "E", suit: "H", rankStr: "K", clickedToken: "K", fromUnknown: true }
    ]
  };
  const partialState = stageSandbox.reconstructContinuationState(partialCtx);
  assert(partialState.startTrickNumForSolve === 1,
         "reconstructContinuationState partial trick keeps trickNum 1");
  assert(partialState.curTrickForSolve.join(" ") === "SA HK",
         "reconstructContinuationState partial curTrickForSolve: " + partialState.curTrickForSolve.join(" "));
  assert(partialState.remainingBeforeTrickK.E.H.includes("K") &&
         !partialState.remainingBeforeTrickK.U.H.includes("K"),
         "reconstructContinuationState moves unknown card HK from U to E");

  const fullTrickCtx = {
    trickNum: 1,
    leaderIdx: 0,
    nsTricksBefore: 0,
    prefixTrickRows: [],
    playedStates: null,
    proposedCards: [
      { seatIdx: 0, seatName: "N", suit: "S", rankStr: "A", clickedToken: "A", fromUnknown: false },
      { seatIdx: 1, seatName: "E", suit: "S", rankStr: "8", clickedToken: "8", fromUnknown: true },
      { seatIdx: 2, seatName: "S", suit: "S", rankStr: "3", clickedToken: "3", fromUnknown: false },
      { seatIdx: 3, seatName: "W", suit: "S", rankStr: "9", clickedToken: "9", fromUnknown: true }
    ]
  };
  const fullState = stageSandbox.reconstructContinuationState(fullTrickCtx);
  assert(fullState.startTrickNumForSolve === 2,
         "reconstructContinuationState complete trick advances trickNum to 2");
  assert(fullState.nsTricksBeforeSolve === 1,
         "reconstructContinuationState complete trick increments nsTricksBeforeSolve");
  assert(fullState.leaderForSolve === "NORTH",
         "reconstructContinuationState complete trick sets winner NORTH as leader");
  assert(fullState.prefixTricksToSplice.length === 1 &&
         fullState.prefixTricksToSplice[0].isProposedTrick === true,
         "reconstructContinuationState appends proposed trick to prefixTricksToSplice");

  // Full handleComputeContinuationClick with mocked apiSolve
  vm.runInContext("activeProposalContext = " + JSON.stringify(partialCtx) + ";", stageSandbox);
  let capturedContPayload = null;
  stageSandbox.apiSolve = async (payload) => {
    capturedContPayload = payload;
    return {
      ok: true,
      status: 200,
      json: async () => ({
        success: true,
        tricks_won: 3,
        total_boards: 10,
        covered_boards: 9,
        success_boards: 9,
        failure_boards: 1,
        solve_ms: 15.0,
        invariant_ms: 0.5,
        tree: { id: 0, label: "#1: SA (HK) S3 (S8)", boards: [0], children: [] },
        sample_hands: [],
        failure_sample_hands: []
      })
    };
  };
  await stageSandbox.handleComputeContinuationClick();
  assert(capturedContPayload !== null, "handleComputeContinuationClick invoked apiSolve");
  assert(capturedContPayload.reuse_deals === true,
         "handleComputeContinuationClick sets reuse_deals=true");
  assert(capturedContPayload.cur_trick.join(" ") === "SA HK",
         "handleComputeContinuationClick sends cur_trick SA HK");
  assert(capturedContPayload.requirements &&
         capturedContPayload.requirements.E &&
         capturedContPayload.requirements.E.suit_max &&
         capturedContPayload.requirements.E.suit_max.S === 0,
         "handleComputeContinuationClick records East void in Spades when showing out");
  assert(getStageEl("statusBox").className === "status-box status-success",
         "handleComputeContinuationClick sets success status");
  assert(getStageEl("statusMessage").textContent.startsWith("Computed Alt line 1:"),
         "handleComputeContinuationClick sets Alt line 1 status message: " +
         getStageEl("statusMessage").textContent);
  assert(getStageEl("solveBtn").disabled === false &&
         getStageEl("computeNewLineBtn").disabled === true,
         "handleComputeContinuationClick re-enables solveBtn and updates propose bar in finally");
  const metricNames = stageSandbox._sentryMetrics.map(m => m.name);
  assert(metricNames.includes("hand_loaded") &&
         metricNames.includes("solve_started") &&
         metricNames.includes("solve_completed") &&
         metricNames.includes("solve_failed") &&
         metricNames.includes("propose_line_used"),
         "Extracted stage helpers emit expected Sentry telemetry metrics: " +
         metricNames.join(", "));
})().catch((e) => {
  console.error(e);
  process.exit(1);
});
)NODE"), 0);
}

TEST(ServerTest, DecisionTreeHtmlOverlayAndCameraBehaviorInNodeVm) {
  EXPECT_EQ(RunNodeVmScript(R"NODE(
const assert = (cond, msg) => {
  if (!cond) { console.error("ASSERT FAILED:", msg); process.exit(1); }
};
const path = require("path");
let resizeCb = null;
const { sb, getEl } = createDomSandbox({
  ResizeObserver: class {
    constructor(cb) { resizeCb = cb; }
    observe() {}
  },
  panX: 0, panY: 0, zoomLevel: 1.0,
  isDragging: false, startX: 0, startY: 0,
  currentTreeData: null, currentSolveData: null, currentCenteredNode: null,
  currentInspectedState: null, activeTrickCardStates: null,
  activeProposalContext: null, hasComputedProposedLine: false,
  activeTracedBoardId: null, activeTracedDeal: null, activeTracedNodeSet: null,
  leaderSelect: { value: "NORTH" }, trumpSelect: { value: "SPADES" },
  inputEast: { value: "" }, inputWest: { value: "" }, inputUnknownCards: { value: "" },
  sampleHandsGrid: null, compareLinesResults: null,
  isCompactInspectorViewport: () => false,
  setInspectorCollapsed: (c) => getEl("treeInspectorPanel").classList.toggle("collapsed", !!c),
  getActiveInitialCurTrick: () => [],
  updateDealSvg: () => {},
  applyProposalStateToSvg: () => {
    getEl("proposeLineBar").classList.toggle("hidden", !sb.activeProposalContext);
  },
  updateProposeLineBarUI: () => {
    getEl("proposeLineBar").classList.toggle("hidden", !sb.activeProposalContext);
  },
  emitSentryMetricCount: () => {},
  activateTab: () => {},
  parseHandToSuits: () => ({ S: "-", H: "-", D: "-", C: "-" }),
  tokenizeSuitRanks: () => [],
  countUnknownCardsString: () => 0,
  clonePlayStates: (s) => s,
  formatCardTokensForFrontend: (s) => s
});
const treeViewport = getEl("treeViewport");
treeViewport.clientWidth = 800;
treeViewport.clientHeight = 500;
const treeRootGroup = getEl("treeRootGroup");
const treeHtmlOverlay = getEl("treeHtmlOverlay");
getEl("proposeLineBar").classList.add("hidden");
sb.treeViewport = treeViewport;
sb.treeRootGroup = treeRootGroup;
sb.treeHtmlOverlay = treeHtmlOverlay;
sb.treeInspectorPanel = getEl("treeInspectorPanel");
sb.inspectorContent = getEl("inspectorContent");
sb.traceHandInput = getEl("traceHandInput");
sb.traceHandBtn = getEl("traceHandBtn");
sb.clearTraceHandBtn = getEl("clearTraceHandBtn");
sb.traceHandError = getEl("traceHandError");
sb.zoomInBtn = getEl("zoomInBtn");
sb.zoomOutBtn = getEl("zoomOutBtn");
sb.resetZoomBtn = getEl("resetZoomBtn");

const code = fs.readFileSync(path.join(staticDir, "decision_tree.js"), "utf8");
vm.runInContext(code, sb);

const tree = {
  id: 0, type: "action", label: "Trick 1: SA S2 S3 S4", trick: "SA S2 S3 S4",
  total_boards: 10, success_boards: 8, failure_boards: 2, boards: [0, 1],
  children: [
    {
      id: 1, type: "action", condition: "when E plays S2", label: "Trick 2: HA H2 H3 H4",
      trick: "HA H2 H3 H4", total_boards: 10, success_boards: 8, boards: [0],
      children: [{
        id: 3, type: "outcome", label: "Contract Made (8/10 boards) (10 tricks won by N/S)",
        ns_tricks: 10, total_boards: 10, success_boards: 8, boards: [0], children: []
      }]
    },
    {
      id: 2, type: "outcome", condition: "when E plays SK", failure: true,
      label: "Hand Failed (2/10 boards) (8-9 tricks won by N/S)",
      ns_tricks: 8, total_boards: 10, failure_boards: 2, boards: [1], children: []
    }
  ]
};
sb.currentSolveData = { total_boards: 10, leader: "NORTH", tree };
sb.currentTreeData = tree;

// 1. Initial solve top-anchors rootNode within 32px and keeps #proposeLineBar hidden
sb.expandAndInspectNode(tree, tree, null, false, { isInitialSolve: true });
assert(sb.panY >= 0 && sb.panY <= 32, "Initial solve top-anchors root within 32px: " + sb.panY);
assert(getEl("proposeLineBar").classList.contains("hidden"),
       "Initial solve keeps #proposeLineBar hidden before trick selection");
assert(treeHtmlOverlay.style.transform.includes("translate("),
       "HTML overlay transform syncs with pan/zoom");

// 2. Expand All -> clicking a card preserves all expanded nodes
sb.setAllCollapsed(tree, false);
sb.renderDecisionTree(tree, false);
const countCards = () => treeHtmlOverlay.children.filter(c => c.className.includes("tree-node-card")).length;
const countPills = () => treeHtmlOverlay.children.filter(c => c.className.includes("tree-edge-pill")).length;
assert(countCards() === 4, "Expand All renders all 4 HTML cards, got " + countCards());
assert(countPills() === 2, "Expand All renders 2 HTML edge pills, got " + countPills());
tree.children[1]._cardBtn.click();
assert(countCards() === 4, "Clicking a card preserves all 4 expanded nodes, got " + countCards());

// 3. Clicking 28px toggle button collapses only that node's descendants
tree.children[0]._toggleBtn.click();
assert(tree.children[0]._collapsed === true, "Toggle collapses clicked node");
assert(countCards() === 3, "Only toggled node descendant collapsed, got " + countCards());
tree.children[0]._toggleBtn.click();
assert(tree.children[0]._collapsed === false && countCards() === 4,
       "Second toggle expands descendants back to 4 cards");

// 4. ResizeObserver updates panX when viewport width changes
const panBefore = sb.panX;
treeViewport.clientWidth = 600;
resizeCb([{ contentRect: { width: 800, height: 500 } }]);
resizeCb([{ contentRect: { width: 600, height: 500 } }]);
assert(sb.panX !== panBefore, "ResizeObserver updates panX on viewport resize");
)NODE"), 0);
}
