<!--
SPDX-FileCopyrightText: Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)
SPDX-License-Identifier: MPL-2.0
-->

# Examples

This project ships examples in both C++ and Python that demonstrate how to read/write OSI trace files and convert between formats. Use them as reference implementations for API usage and expected file formats.

## C++ examples

- [example_mcap_reader.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/example_mcap_reader.cpp) — MCAP read, metadata inspection, FilenameUtils
- [example_mcap_writer.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/example_mcap_writer.cpp) — MCAP write, both metadata overloads, config constants
- [example_mcap_multi_channel_writer.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/example_mcap_multi_channel_writer.cpp) — Multi-topic MCAP with mixed OSI and custom channels
- [example_single_channel_binary_reader.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/example_single_channel_binary_reader.cpp) — `.osi` binary read
- [example_single_channel_binary_writer.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/example_single_channel_binary_writer.cpp) — `.osi` binary write
- [example_txth_reader.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/example_txth_reader.cpp) — `.txth` text read
- [example_txth_writer.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/example_txth_writer.cpp) — `.txth` text write
- [optimize_mcap_compression.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/optimize_mcap_compression.cpp) — Re-encode MCAP files with optimal zstd/lz4 chunk compression
- [convert_osi2mcap.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/convert_osi2mcap.cpp) — convert `.osi` to `.mcap`
- [convert_gt2sv.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/convert_gt2sv.cpp) — convert GroundTruth to SensorView
- [benchmark.cpp](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/benchmark.cpp) — throughput benchmark for all formats

### Build C++ examples

Examples are built as part of the normal build:

```bash
make build cpp
```

### Run C++ examples

Binaries are in `build-vcpkg/cpp/examples/` (or `build/cpp/examples/` for the base preset).

```bash
./build-vcpkg/cpp/examples/example_mcap_reader input.mcap
```

For more details, see [cpp/examples/README.md](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/cpp/examples/README.md).

## Python examples

- [example_mcap_reader.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/example_mcap_reader.py) — MCAP read, metadata inspection
- [example_mcap_writer.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/example_mcap_writer.py) — MCAP write, both metadata APIs, config constants
- [example_mcap_multi_channel_writer.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/example_mcap_multi_channel_writer.py) — Multi-topic MCAP with mixed OSI and custom channels
- [example_single_channel_binary_reader.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/example_single_channel_binary_reader.py) — `.osi` binary read
- [example_single_channel_binary_writer.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/example_single_channel_binary_writer.py) — `.osi` binary write
- [example_txth_reader.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/example_txth_reader.py) — `.txth` text read
- [example_txth_writer.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/example_txth_writer.py) — `.txth` text write
- [example_reader_factory.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/example_reader_factory.py) — Format auto-detection, timestamp utilities, and FilenameUtils
- [example_channel_reader.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/example_channel_reader.py) — Format-agnostic single-channel reader API
- [optimize_mcap_compression.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/optimize_mcap_compression.py) — Re-encode MCAP files with optimal zstd/lz4 chunk compression
- [convert_osi2mcap.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/convert_osi2mcap.py) — convert `.osi` to `.mcap`
- [benchmark.py](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/benchmark.py) — throughput benchmark for all formats

### Setup Python environment

```bash
make setup
```

### Run Python examples

```bash
python python/examples/example_mcap_writer.py
python python/examples/example_mcap_reader.py .playground/sv_example.mcap
```

For more details, see [python/examples/README.md](https://github.com/lichtblick-suite/asam-osi-utilities/blob/main/python/examples/README.md).
