# Bridge High Line Solver — Web Server & Interactive Single-Page Application (SPA)

This document provides complete instructions on how to build, run, and use the embedded C++ Web Server (`bridge_server`) and interactive Single-Page Application (SPA) UI for **Bridge High Line Solver**.

---

## Table of Contents

1. [Overview](#overview)
2. [Architecture](#architecture)
3. [Building the Web Server](#building-the-web-server)
4. [Running the Web Server](#running-the-web-server)
5. [Web Interface User Guide](#web-interface-user-guide)
   - [Interactive Deal Setup & Compass View](#interactive-deal-setup--compass-view)
   - [Contract & Trump Controls](#contract--trump-controls)
   - [Quick-Load Deal Presets & Hand Import](#quick-load-deal-presets--hand-import)
   - [Hand Requirements & Fuzzy Deal Constraints](#hand-requirements--fuzzy-deal-constraints)
   - [Interactive Decision Tree Explorer](#interactive-decision-tree-explorer)
6. [REST API Reference](#rest-api-reference)
   - [`GET /api/health`](#get-apihealth)
   - [`POST /api/solve`](#post-apisolve)

---

## Overview

The `bridge_server` executable embeds a lightweight HTTP microserver that delivers an interactive Single-Page Application (SPA) directly from memory. It allows users to:
- Enter and visualize bridge deal card distributions across all four hands (North, East, South, West) using standard bridge card notation.
- Select trump suits, lead positions, and target trick counts.
- Specify High Card Point (HCP) ranges and suit length constraints for partial or fuzzy deal solving.
- Compute double-dummy optimal play lines using the Double Dummy Solver (DDS) engine.
- Explore multi-trick optimal decision trees with expandable/collapsible nodes, zoom (+/-), pan (drag & drop), and board coverage analytics.

---

## Architecture

- **Self-Contained C++ Server & Embedded Static Assets**: Built entirely in C++17 with no external file server, Node.js build runtime, or specific working directory required at runtime. All static HTML, CSS, JavaScript (`web/static/`), deal presets (`web/presets.json`), in-app guides (`docs/user-guide.md`, `docs/bridge-strategy.md`), and guide screenshots (`docs/images/*.png`) are automatically compiled into `web_assets.h` during build. At runtime in the browser, the web UI loads two external client-side scripts from CDNs:
  - **Sentry Browser SDK v11.8.0** (`https://browser.sentry-cdn.com/11.8.0/bundle.logs.metrics.min.js`, loaded in `web/static/index.html`) for runtime error reporting, usage metrics, and user feedback.
  - **PDF.js v3.11.174** (`pdf.min.js` and `pdf.worker.min.js` from `https://cdnjs.cloudflare.com/ajax/libs/pdf.js/3.11.174/`, dynamically loaded on demand by `web/static/photo_scanner.js` when importing PDF hand records).
- **Browser Telemetry, PII & Feedback Relay**: `web/static/telemetry_and_help.js` initializes Sentry with `sendDefaultPii: true`, `ip_address: '{{auto}}'`, an anonymous `localStorage` browser ID, and `release: bridge-high-line@<version>`, attaching active deal/explorer context snapshots to runtime error reports. When direct browser requests to `*.ingest.us.sentry.io` are blocked (for example, by ad-blockers), user feedback submissions fall back to a Google Apps Script HTTPS relay (`script.google.com`, source in `web/sentry_feedback_tunnel.gs`) that validates the DSN and forwards the feedback envelope to Sentry.
- **Client State Machine & SVG Specification**: Complete client state variable dictionaries, Mermaid transition diagrams, event dispatch sequences, JSDoc type contracts, and SVG DOM schema contracts are specified in [`docs/web_frontend_architecture.md`](docs/web_frontend_architecture.md).
- **Factored Deal Presets**: Quick-load deal presets are defined in a clean, human-readable JSON format at `web/presets.json` and served via `/api/presets` / `/presets.json` endpoints.
- **Microserver Backend**: Utilizes embedded `cpp-httplib` and `nlohmann/json` under `third_party/` to handle HTTP requests and JSON REST API endpoints asynchronously or synchronously.
- **Interactive SVG Renderer**: Uses native browser SVG rendering for high-performance rendering of decision trees and deal cards without heavy external JS framework dependencies.

---

## Building the Web Server

### Prerequisites
- **CMake**: 3.20 or newer
- **C++ Compiler**: C++17 support (GCC 8+, Clang 7+, MSVC 2019+)
- **OpenMP**: Standard C++ OpenMP runtime

### Using CMake (Linux & macOS)

```bash
# Configure the build directory (if not already configured)
cmake -B build

# Build the bridge_server binary
cmake --build build --target bridge_server -j4
```

### Using Makefile (Linux / macOS Convenience Wrapper)

```bash
# Build all targets including bridge_server
make

# Or build bridge_server explicitly
make bridge_server
```

### Windows 10 / 11 Build Instructions

#### Option 1: Visual Studio / MSVC (Developer Command Prompt)
```cmd
# Configure using the Visual Studio generator
cmake -B build -G "Visual Studio 17 2022"

# Build bridge_server in Release mode
cmake --build build --config Release --target bridge_server -j4
```

#### Option 2: MSYS2 / MinGW-w64
```bash
cmake -B build
cmake --build build --target bridge_server -j4
```

#### Option 3: WSL2 (Windows Subsystem for Linux)
```bash
cmake -B build && cmake --build build --target bridge_server -j4
```

---

## Running the Web Server

Once built, the binary is located at `./build/bridge_server` (or `./build/Release/bridge_server.exe` on Windows Visual Studio builds).

### Command-Line Usage

```bash
./build/bridge_server [OPTIONS]
```

#### Options:
| Flag | Long Flag | Description | Default |
| --- | --- | --- | --- |
| `-p` | `--port` | HTTP listening port number | `8080` |
| `-h` | `--host` | HTTP host interface IP address | `0.0.0.0` |
| | `--help` | Display usage information and exit | N/A |

### Example Commands

Start server on default port `8080`:
```bash
./build/bridge_server
```

Start server on custom port `9090` listening only on localhost:
```bash
./build/bridge_server -p 9090 -h 127.0.0.1
```

Using Makefile convenience target:
```bash
make run_server
```

When started, the server outputs confirmation to stdout:
```text
=========================================================
 Bridge High Line Solver & Interactive Decision Tree Server
=========================================================
 Server listening at: http://localhost:8080
 Press Ctrl+C to stop.
=========================================================
```

---

## Web Interface User Guide

Open your web browser and navigate to:
```text
http://localhost:8080
```

### Interactive Deal Setup & Compass View

The deal setup panel features a standard four-compass direction layout (**North**, **East**, **South**, **West**):

1. **Card Input Fields**: Enter card distributions for each hand using standard suit rank notation:
   - Example: `S AKQ2 H JT9 D 876 C 543`
   - Suits: `S` (Spades ♠), `H` (Hearts ♥), `D` (Diamonds ♦), `C` (Clubs ♣).
   - Ranks: `A`, `K`, `Q`, `J`, `T` (10), `9` down to `2`.
   - Cards within a suit can be separated by spaces or concatenated (e.g. `S AKQ2` or `S A K Q 2`).
2. **Real-time Card Display**: As cards are entered, suit symbols are color-coded (Spades/Clubs in black, Hearts/Diamonds in red).

### Contract & Trump Controls

- **Trump Suit**: Select the contract trump suit (**Spades ♠**, **Hearts ♥**, **Diamonds ♦**, **Clubs ♣**, **Notrump**).
- **Leader**: Select the opening lead hand (**North**, **East**, **South**, **West**).
- **Tricks (`#targetTricks`)**: Enter the minimum trick target (1 to 13) for line finding and analysis.
- **Solve & Test Deal Controls**: Configure **Random deals for solve** (default `100`), **Random deals for test** (default `10,000`, `0` to skip out-of-sample finalist evaluation), **Progressive solve** (two-stage progressive search, checked by default), **Threads**, and **■ Stop** to cancel an in-progress solve.

### Quick-Load Deal Presets & Hand Import

Use the **Preset** dropdown (`#presetSelect`) in the upper-left header to load built-in deals—such as **Simple Finesse (Spades)**, **4-Card Endplay Deal**, **Squeeze Deal (NT)**, **9-Card Hearts Deal**, **Safety Play Deal (NT)**, **12-Card Spades Deal (4S)**, **Restricted Choice (7S)**, **Mollo 6S**, and **2-Way Finesse**—or click **📥 Import Hand** to load PDFs, photos/screenshots, PBN/LIN files, or plain-text deals.

### Hand Requirements & Fuzzy Deal Constraints

When dealing with unknown or partially specified cards (fewer than 52 total known cards):
- Expand the **Hand Requirements** section.
- **Unknown Cards (Defender Pool)**: List the unseen defender cards (supporting specific ranks or `x` spot cards).
- **HCP Range**: Specify minimum and maximum High Card Points (`hcp_low`, `hcp_high`) expected for each defender hand.
- **Suit Minimums**: Specify minimum expected length for specific suits.
- The solver uses these constraints during Monte Carlo line-finding simulation to evaluate success probabilities across matching candidate boards.

### Interactive Decision Tree Explorer

Click **⚡ Solve Deal** to execute the solver. The **Decision Tree** tab will render the decision tree:

1. **Multi-Trick Lines**:
   - For full or partial deal solves, optimal play sequences are structured in a multi-level hierarchy:
     `Trick 1` $\rightarrow$ `Trick 2` $\rightarrow$ `Trick 3` $\rightarrow$ `Trick 4` $\rightarrow$ `Contract Outcome`.
2. **Primary-Path Expansion & Clicking Nodes/Edges**:
   - On solve, the tree automatically expands the primary path from the root down to a leaf.
   - Click any trick node, edge arrow, or condition badge to expand and inspect that branch in the **Line Inspector** side panel.
   - Use **Inspector ◧** (`#toggleInspectorBtn`) to toggle the Line Inspector panel, and **Expand All** / **Collapse All** to toggle the entire tree state.
3. **Interactive Viewport Controls**:
   - **Zoom In (`+`) / Zoom Out (`-`)**: Adjust the tree zoom level. You can also use mouse wheel scrolling over the canvas.
   - **Pan (Drag & Drop)**: Click and drag anywhere on the tree canvas to move the view.
   - **Reset View (`#resetZoomBtn`)**: Restores the default centering and zoom level.
4. **Summary & Analytics**:
   - Displays **Tricks Won**, **Optimal Lead**, **Success Rate** and **Failure Rate** (from the `10,000`-deal out-of-sample evaluation when enabled, or the solve sample otherwise), **Finalist Lines** switching, execution timing breakdown, and **Distribution Summary** / **Sample Hands** / **Compare Lines** tabs.

---

## REST API Reference

The server exposes REST JSON endpoints for programmatic integration.

### `GET /api/health`

Checks server health status.

#### Response Example
```json
{
  "service": "bridge_solver_http_server",
  "status": "ok"
}
```

#### Example Request (`curl`)
```bash
curl http://localhost:8080/api/health
```

---

### `POST /api/solve`

Solves a deal configuration and generates the interactive decision tree structure.

#### Request Body Schema (JSON)

| Field | Type | Allowed Range | Default | Description |
| --- | --- | --- | --- | --- |
| `hands` | `object` | Valid card strings per hand | *Required* | Hand holdings for compass directions (`"N"`, `"E"`, `"S"`, `"W"`). |
| `trump` | `string` | `"NOTRUMP"`, `"SPADES"`, `"HEARTS"`, `"DIAMONDS"`, `"CLUBS"` | `"NOTRUMP"` | Contract trump suit. |
| `leader` | `string` or `int` | `"NORTH"`, `"EAST"`, `"SOUTH"`, `"WEST"` (or `0`..`3`) | `"NORTH"` | Opening lead direction or trick leader. |
| `min_tricks` | `int` | `1` to `13` | `1` | Minimum tricks required to make contract. |
| `num_iters` | `int` | `1` to `1000` | `10` | Number of sample deals generated for incomplete hands. |
| `requirements` | `object` | JSON requirements object | `{}` | Hand constraint specifications per player. |
| `progressive` | `bool` | `true`, `false` | `true` | Enables two-stage progressive search engine for large deal counts. |
| `progressive_stage1_deals` | `int` | `5` to `100` | `25` | Number of sample deals explored in Stage 1 relaxed search. |
| `eval_iters` | `int` | `0` to `100000` | `10000` (if `num_iters >= 50`), else `0` | Out-of-sample Monte Carlo evaluation deals for ranking finalist lines. |
| `eval_max_ms` | `double` | `>= 0.0` | `8000.0` (native) / `4000.0` (WASM) if `num_iters >= 50`, else `0.0` | Time budget in milliseconds for out-of-sample evaluation. |
| `eval_seed` | `int` | `0` to `2^64 - 1` | `0` | Random number generator seed for out-of-sample deals (`0` uses entropy). |
| `max_finalists` | `int` | `1` to `16` | `3` (if multi-finalist eligible), else `1` | Maximum number of distinct finalist lines returned. |
| `equiv_diff_pct` | `double` | `0.0` to `0.5` | `0.01` | Tolerance threshold fraction for clustering equivalent finalist lines. |

#### Example Request Body
```json
{
  "hands": {
    "N": "S A4 H A D A C A",
    "E": "S K H K D K C K",
    "S": "S Q H Q D Q C Q",
    "W": "S J H J D J C J"
  },
  "trump": "NOTRUMP",
  "leader": "NORTH",
  "min_tricks": 1,
  "progressive": true,
  "progressive_stage1_deals": 25,
  "eval_iters": 10000,
  "eval_max_ms": 8000.0,
  "eval_seed": 0
}
```

#### Example Request (`curl`)
```bash
curl -X POST http://localhost:8080/api/solve \
  -H "Content-Type: application/json" \
  -d '{
    "hands": {
      "N": "S A4 H A D A C A",
      "E": "S K H K D K C K",
      "S": "S Q H Q D Q C Q",
      "W": "S J H J D J C J"
    },
    "trump": "NOTRUMP",
    "leader": "NORTH",
    "min_tricks": 1,
    "progressive": true
  }'
```

#### Response Body Schema (JSON)
```json
{
  "success": true,
  "tricks_won": 4,
  "best_lead": "SA",
  "sequence": "SA SK SQ SJ / HA HK HQ HJ / DA DK DQ DJ / CA CK CQ CJ",
  "total_boards": 1,
  "covered_boards": 1,
  "success_boards": 1,
  "failure_boards": 0,
  "num_threads": 4,
  "elapsed_ms": 1.42,
  "solve_ms": 1.10,
  "eval_ms": 0.0,
  "invariant_ms": 0.15,
  "tree": {
    "id": "node_1",
    "type": "action",
    "label": "Optimal Lines (1 variant)",
    "collapsed": false,
    "children": [
      {
        "id": "node_2",
        "type": "action",
        "label": "Trick 1: SA SK SQ SJ",
        "trick": "SA",
        "collapsed": false,
        "children": [
          {
            "id": "node_3",
            "type": "action",
            "label": "Trick 2: HA HK HQ HJ",
            "trick": "HA",
            "collapsed": true,
            "children": [ ... ]
          }
        ]
      }
    ]
  }
}
```

#### Response Execution Timing and Statistics Fields

| Field | Type | Description |
| --- | --- | --- |
| `success` | `bool` | Indicates whether the solver finished successfully. |
| `tricks_won` | `int` | Maximum double-dummy tricks won by declarer. |
| `best_lead` | `string` | Recommended opening lead card. |
| `sequence` | `string` | Text summary of the primary play sequence. |
| `total_boards` | `int` | Total count of sample deals analyzed during search. |
| `covered_boards` | `int` | Number of sample deals solved by the primary decision tree. |
| `success_boards` | `int` | Number of sample deals where declarer makes `min_tricks`. |
| `failure_boards` | `int` | Number of sample deals where declarer fails to make `min_tricks`. |
| `num_threads` | `int` | Number of worker threads used during parallel search. |
| `elapsed_ms` | `double` | Total wall-clock time in milliseconds for the HTTP request. |
| `solve_ms` | `double` | Wall-clock time in milliseconds spent in double-dummy tree search (Stage 1 and Stage 2). |
| `eval_ms` | `double` | Wall-clock time in milliseconds spent in out-of-sample Monte Carlo finalist evaluation. |
| `invariant_ms` | `double` | Wall-clock time in milliseconds spent computing deal set joint suit and honor invariants. |
| `tree` | `object` | Root node of the interactive decision tree structure. |
