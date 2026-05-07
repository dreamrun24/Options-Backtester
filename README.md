# Options Backtester Task 1: Databento Eurex EOBI Ingestion

This directory contains a dependency-free C++17 ingestion layer for Databento Eurex EOBI MBO NDJSON files.

## Files

- `MarketDataEvent.hpp`: common event representation, flag decoding, and printable event formatting.
- `task1_standard.cpp`: single-file parser and diagnostic printer.
- `task1_hard.cpp`: multi-file threaded ingestion benchmark with flat and hierarchy merge strategies.
- `README.md`: build, usage, and design notes.

## Build

Use the exact requested commands:

```bash
g++ -std=c++17 -O2 -Wall -Wextra -o task1 task1_standard.cpp
g++ -std=c++17 -O2 -Wall -Wextra -pthread -o task1_hard task1_hard.cpp
```

On Windows with MinGW, the output binaries may be named `task1.exe` and `task1_hard.exe`.

## Compiler Requirement

This project uses C++17 headers such as `<optional>` and `<filesystem>`, so GCC 5.3 is too old. If the build fails with:

```text
fatal error: optional: No such file or directory
```

check the active compiler:

```bash
g++ --version
```

Use GCC 8 or newer, or another C++17-capable compiler. On Windows, a common fix is to install a modern MinGW-w64 compiler and make sure its `bin` directory appears on `PATH` before older compiler installations.

## Usage

Standard task, reading one MBO NDJSON file:

```bash
./task1 ./data/sample-day.mbo.json
```

Hard task, benchmarking all NDJSON-like files in a folder:

```bash
./task1_hard ./data both
./task1_hard ./data flat
./task1_hard ./data hierarchy
```

The hard task discovers files ending in `.mbo.json`, `.json`, `.ndjson`, or `.txt`, sorts them by filename, starts one producer per file, and dispatches the final merged chronological stream to one consumer.

## Data Model

`MarketDataEvent` stores both Databento receive time and exchange event time:

- `ts_recv`: Databento receive timestamp and the ordering key.
- `ts_event`: exchange timestamp, retained for analysis but not used for merging.
- `price`: `std::optional<double>`, because clear-book events have JSON `null`.
- `order_id`: parsed from a quoted JSON string and converted with `std::stoull`.
- `flags`: stored as `uint8_t` and decoded by `flagsString()`.

## Why Sort By `ts_recv`

The merge key is always `ts_recv`, not `ts_event`. Databento receive timestamps are the index timestamps and are monotonic for these files. Exchange timestamps can be non-monotonic because different exchange gateways can have small clock skews. The ISO-8601 nanosecond UTC format sorts correctly as a plain string, so lexicographic comparison is also chronological comparison.

## Why No Third Party JSON Library

The task explicitly requires zero external dependencies. Both programs include a small purpose-built JSON parser using only the C++17 standard library. It supports the fields needed here: nested objects, strings with escapes, numeric tokens, and `null`.

## Why `std::optional<double>` For Price

The MBO schema uses decimal strings for normal order prices and JSON `null` for clear-book records. `std::optional<double>` preserves that distinction directly: a present value means a real price, and `std::nullopt` means the feed did not provide one.

## Merge Strategies

Flat merge:

- One merger thread owns a single min-heap.
- It seeds the heap with one event from each source queue.
- It repeatedly emits the minimum `ts_recv` event and refills from the same source.
- Complexity is `O(log k)` per event for `k` files.

Hierarchy merge:

- Source queues are paired into binary merge workers.
- Each worker compares the next event from its two inputs and emits the smaller `ts_recv`.
- Intermediate queues are paired again until one final output queue remains.
- This creates a merge tree with depth about `ceil(log2(k))`.

## Threading Design

`BoundedQueue<T>` uses `std::mutex` and `std::condition_variable` with capacity 8192. Producers block when their queues are full, providing back-pressure. Consumers block when queues are empty and exit cleanly once `setDone()` has been called and the queue is drained.

The dispatcher does not print during the benchmark, because console output would dominate runtime. It only increments a counter through `processMarketDataEvent`.
