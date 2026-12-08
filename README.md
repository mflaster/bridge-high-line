# Bridge High Line Solver

A C++17 library and test suite for single-dummy and double-dummy bridge analysis, deal generation, line finding, and integration with the Double Dummy Solver (DDS) engine. Includes an embedded C++ HTTP microserver and interactive Single-Page Web Application (SPA) for deal visualization and decision tree exploration.

## System Architecture & Documentation

- **[User Guide](docs/user-guide.md)**: How to load hand records (PDFs, photos, PBNs, text files), explore the interactive decision tree, propose alternative lines, and compare competing strategies.
- **[Bridge Strategy Guide](docs/bridge-strategy.md)**: High-level explanation for bridge players of how single-dummy sampling, conditional decision trees, and the adversarial defense pass work.
- **[Solver Heuristics & Special Cases Reference](docs/solver-heuristics.md)**: Complete technical inventory of Step-0/Step-1/Step-2/Step-3 solver heuristics, `ExtraBranches()` tie-breaking, progressive search pruning, pattern generalization, and adversarial rescoring.
- **[Decision Tree Simulation & Failure Indexing Architecture](docs/decision-tree-and-simulation.md)**: Specification of the unified `ConditionalLine::SimulateBoard` engine, adversarial vs. non-adversarial simulation modes, and failure trace indexing for the web tree serializer.
- **[Web Frontend Architecture & Client State Machine](docs/web_frontend_architecture.md)**: Formal client state machine, event dispatch lifecycles, JSDoc contracts, and SVG/DOM rendering data contracts for the interactive SPA.

Comprehensive architectural documentation, interactive Mermaid diagrams, sequence diagrams, and component layer descriptions are available in [docs/architecture.md](docs/architecture.md):

- **[Component Topology Diagram](docs/architecture.md#1-top-level-component-topology)**: Visual map of analytical engines (including `CrossHandDealSetSummarizer`), performance utilities (`line_finder_perf`), solvers, state management, and core data primitives.
- **[Line-Finding Sequence Diagram](docs/architecture.md#2-line-finding-evaluation-sequence-diagram)**: Runtime workflow detailing stochastic deal sampling, hand constraint validation, DDS solver invocation, conditional decision tree construction, and cross-hand deal set summarization.
- **[Module Overview Tables](docs/architecture.md#3-module-overview-tables)**: Header locations, architectural responsibilities, and public routines for system modules across:
  - **[Analytical Engines Layer](docs/architecture.md#31-analytical-engines-layer)** (`LineFinder`, `FuzzyBoardState`, `ConditionalLine`, `CrossHandDealSetSummarizer`)
  - **[Solvers & Strategy Layer](docs/architecture.md#32-solvers--strategy-layer)** (`OptimalPlayTree`, `DDS C++ Interface`, `Solver`, `SolverCache`)
  - **[State Management Layer](docs/architecture.md#33-state-management-layer)** (`BoardState`)
  - **[Core Data Primitives Layer](docs/architecture.md#34-core-data-primitives-layer)** (`Card`, `Hand`, `HandRequirements`, `Deal`)
  - **[Performance Utilities Layer](docs/architecture.md#35-performance-utilities-layer)** (`line_finder_perf`)

## Features & Third-Party Dependencies

All external dependencies are automatically fetched, configured, and built via CMake `FetchContent` or embedded in `third_party/`. No manual pre-installation of libraries is required:

- **Double Dummy Solver (`dds`)**: v2.9.0 static library build with OpenMP support, by Bo Haglund and Soren Hein ([`dds-bridge/dds`](https://github.com/dds-bridge/dds)).
- **GoogleTest (`gtest`)**: v1.14.0 test framework.
- **glog**: Google Logging library (v0.7.1).
- **Boost**: C++ Header libraries (v1.83.0).
- **Embedded Web Assets & HTTP Microserver**: C++17 single-binary microserver powered by embedded `cpp-httplib` and `nlohmann/json`.
- **SAYCBridge (`saycbridge`)**: Fetched via CMake `FetchContent` from [`eseidel/saycbridge`](https://github.com/eseidel/saycbridge); its `z3b` SAYC constraint expressions and priority hierarchy are compiled at build time into `sayc_generated.h` for `WouldBid` evaluation in both C++ and WebAssembly.

See [**ACKNOWLEDGEMENTS.md**](ACKNOWLEDGEMENTS.md) for full credits and license notices.

## Prerequisites

- **CMake**: 3.20 or newer
- **C++ Compiler**: C++17 support (e.g. GCC 8+, Clang 7+, MSVC 2019+)
- **OpenMP**: C++ OpenMP runtime (installed with standard GCC/Clang development toolchains)

## How to Build

### Using CMake (Linux & macOS)

```bash
# Configure the build directory
cmake -B build

# Build all libraries and executables
cmake --build build -j4
```

### Windows 10 Build Instructions

There are three primary ways to build and run the project on Windows 10:

#### Option 1: Visual Studio / MSVC (Recommended Native Build)
1. Install **Visual Studio 2019** or **Visual Studio 2022** with the **"Desktop development with C++"** workload.
2. Open **Developer Command Prompt for VS** (or PowerShell/CMD) and navigate to the project directory:
   ```cmd
   # Configure using the Visual Studio generator
   cmake -B build -G "Visual Studio 17 2022"

   # Build Release binaries
   cmake --build build --config Release -j4

   # Run test suite
   ctest --test-dir build -C Release --output-on-failure
   ```
   *Note: All C++ dependencies (GoogleTest, glog, Boost headers, DDS) are automatically downloaded and built via CMake `FetchContent`.*

#### Option 2: MSYS2 / MinGW-w64 (`g++`)
1. Install [MSYS2](https://www.msys2.org/) and launch the **MINGW64** shell.
2. Install build dependencies:
   ```bash
   pacman -S mingw-w64-x86_64-toolchain mingw-w64-x86_64-cmake make
   ```
3. Build and test using standard CMake or Makefile commands:
   ```bash
   cmake -B build
   cmake --build build -j4
   ctest --test-dir build --output-on-failure
   ```

#### Option 3: WSL2 (Windows Subsystem for Linux)
1. Install Ubuntu via WSL2 (`wsl --install`).
2. Build and test following standard Linux instructions (`cmake -B build && cmake --build build` or `make run_all_tests`).

### Using Makefile (Linux / macOS Convenience Wrapper)

A legacy `Makefile` is provided as a thin wrapper over CMake:

```bash
# Build all targets
make

# Clean build directory
make clean
```

## Web Application & Embedded HTTP Server

The project includes an embedded web server (`bridge_server`) serving an interactive Single-Page Web Application (SPA) for visualizing deal layouts, setting player constraints, and exploring optimal decision trees.

### Quick Start: Building and Running the Web Server

```bash
# Configure the build directory (if not already configured)
cmake -B build

# Build the bridge_server binary
cmake --build build --target bridge_server -j4

# Run the server on port 8080
./build/bridge_server

# Or specify custom host/port:
./build/bridge_server -p 8080 -h 0.0.0.0
```

Once running, open your web browser at:
```text
http://localhost:8080
```

### Key Web Features
- **Interactive Compass Deal Setup**: Enter hand card strings for North, East, South, West with color-coded suit symbols (♠, ♥, ♦, ♣), or import deals from PDFs, photos, PBN/LIN, and text files via **Import Hand**.
- **Contract & Solver Controls**: Select trump suit, lead direction, numeric target tricks input, split **Random deals for solve** (`100`) / **Random deals for test** (`10,000`), **Progressive solve**, and **Stop**.
- **Preset Deal Selector**: Choose built-in classic problems or recently imported hands from the **Preset** dropdown.
- **Hand Requirements**: Define Unknown Cards, High Card Point (HCP) ranges, and suit length minimums for partial/fuzzy deal solver analysis.
- **Interactive SVG Decision Tree Explorer & Line Inspector**:
  - Multi-trick optimal line rendering (`Trick 1` $\rightarrow$ `Trick 2` $\rightarrow$ `Trick 3` $\rightarrow$ `Trick 4`) with automatic primary-path expansion on solve.
  - Clickable nodes, edges, and condition badges synced with the toggleable **Line Inspector** (`Inspector ◧`), plus **Expand All**, **Collapse All**, **Reset View**, and **Save Analysis** (PDF export).
  - **Finalist Lines** ranked on `10,000` out-of-sample test deals, plus **Distribution Summary**, **Sample Hands**, and **Compare Lines** tabs.

For complete details on web application usage, configuration, and REST JSON API endpoints (`/api/health`, `/api/solve`), see [**WEB_SERVER.md**](WEB_SERVER.md).

## Important Build Targets

### Core Library
- **`bridge_lib`**: Static library containing card representations, hand requirements, deal generators/parsers, solver logic, web server endpoints, and DDS interface routines.

### Web Server
- **`bridge_server`**: Embedded C++ HTTP server executable serving the interactive web SPA and REST endpoints (`/api/health`, `/api/solve`).

### Test Executables
- **`basic_test`**: Card representation, hand evaluation, and basic solver behavior.
- **`board_state_test`**: Board state management, move validation, and PBN parsing.
- **`conditional_line_test`**: Conditional line of play evaluation.
- **`dds_test`**: Low-level integration tests with the Double Dummy Solver.
- **`deal_test`**: Hand dealing algorithms, card masking, and key-value deal file parsing.
- **`hand_requirements_test`**: High card points, suit length, and hand shape constraint checkers.
- **`interface_dds_test`**: Higher-level DDS C++ wrapper tests and play tree evaluations.
- **`line_finder_test`**: Line-finding searches across simulated deals.
- **`server_test`**: GoogleTest unit and integration tests for `bridge_server` routes and static web assets.

### Performance Benchmark
- **`line_finder_perf`**: Standalone performance test binary evaluating `LineFinder::Solve` scaling across deal ending sizes (6 to 13 cards per hand) and recording execution benchmarks in `perf/summary.log` and `perf/details.log`. Detailed module specifications are in the [Performance Utilities Layer](docs/architecture.md#35-performance-utilities-layer).

## Running Tests

### Running the Entire Test Suite

Using `ctest`:
```bash
ctest --test-dir build --output-on-failure
```

Or using the Makefile wrapper:
```bash
make run_all_tests
```

### Running Individual Tests

You can run individual GoogleTest binaries directly from `build/` with optional GoogleTest flags:

```bash
# Run deal tests
./build/deal_test

# Run web server tests
./build/server_test

# Filter to specific test cases
./build/basic_test --gtest_filter=*Solver*

# Also run disabled slow tests in line_finder_test
./build/line_finder_test --gtest_also_run_disabled_tests
```

Or run via Makefile convenience targets:

```bash
make run_basic_test
make run_requirements_test
make run_deal_test
make run_dds_test
make run_interface_dds_test
make run_line_finder_test
make run_board_state_test
make run_conditional_line_test
make run_server_test
```

## Performance Benchmarks

A standalone performance benchmark suite evaluating `LineFinder::Solve` execution times and search scaling is located in the `perf/` directory (see [Performance Utilities in Architecture Specification](docs/architecture.md#35-performance-utilities-layer)).

### Running the Performance Test

Execute the benchmark using the shell script or the Makefile wrapper:

```bash
# Run via shell script
./perf/line_finder_perf.sh

# Or run via Makefile wrapper
make run_line_finder_perf
```

### Benchmark Details & Artifacts
- **Source Code**: `perf/line_finder_perf.cc` builds the executable `line_finder_perf`.
- **Benchmark Scope**: Evaluates `LineFinder::Solve` across deal ending sizes from 6 to 13 cards per hand. For each ending size, 3 trials are executed using different deterministic random deals, running 40 Monte Carlo simulations per trial.
- **Log Files**:
  - `perf/summary.log`: High-level summary recording execution time (seconds with 1-decimal precision), trump suit, fit count `(declarer_trump-dummy_trump)`, required trick target (`min_tricks`), solved lines ratio/percentage, and status (`SUCCESS`/`FAILED`).
  - `perf/details.log`: Detailed log output capturing deal structures and solver decision tree metrics for initial trial runs.

## Plain-Text Deal File Format

Deal configurations can be loaded from key-value text files (such as `testdata/sample.deal`):

```text
# Sample deal configuration
north  = S AKQ2 H JT9 D 876 C 543
east   = S JT9 H 8762 D 543 C AKQ
south  = S 876 H AKQ D AKQ2 C 876
west   = S 543 H 543 D JT9 C JT92
trump  = HEARTS
leader = NORTH
```

## Acknowledgements

- **[Double Dummy Solver (`dds`)](https://github.com/dds-bridge/dds)** by **Bo Haglund** and **Soren Hein** (Apache License 2.0) — the double-dummy bridge solver engine used for trick evaluation and play-tree analysis.
- **[SAYCBridge (`eseidel/saycbridge`)](https://github.com/eseidel/saycbridge)** and **[Yarborough (`saycbridge/yarborough`)](https://github.com/saycbridge/yarborough)** by **Eric Seidel**, **Adam Barth**, and **The SAYCBridge Authors** (BSD-3-Clause / Apache License 2.0) — inspiration for the priority-ordered SAYC bidding rules and negative-inference `Pass` logic in `WouldBid`.
- **[`cpp-httplib`](https://github.com/yhirose/cpp-httplib)** by **Yuji Hirose**, **[`nlohmann/json`](https://github.com/nlohmann/json)** by **Niels Lohmann**, **[Boost](https://github.com/boostorg/headers)**, **[`glog`](https://github.com/google/glog)**, **[GoogleTest](https://github.com/google/googletest)**, and **[PDF.js](https://github.com/mozilla/pdf.js)**.

See [**ACKNOWLEDGEMENTS.md**](ACKNOWLEDGEMENTS.md) for complete third-party credits and license notices.


