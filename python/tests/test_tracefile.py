# SPDX-License-Identifier: MPL-2.0
# SPDX-FileCopyrightText: Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)

"""Tests for trace file readers and writers."""

from __future__ import annotations

import struct
import tempfile
from pathlib import Path

import pytest
from osi3.osi_groundtruth_pb2 import GroundTruth
from osi3.osi_sensorview_pb2 import SensorView

from osi_utilities import (
    MessageType,
    MultiTraceReader,
    MultiTraceWriter,
    ProtobufTextFormatTraceReader,
    ProtobufTextFormatTraceWriter,
    ReadStatus,
    SingleTraceReader,
    SingleTraceWriter,
    TraceFileFormat,
    create_reader,
)
from osi_utilities.api.types import ChannelSpecification
from osi_utilities.filename import infer_message_type_from_filename, parse_osi_trace_filename
from osi_utilities.tracefile.configure import configure_reader
from osi_utilities.tracefile.format import get_trace_file_format

# ===========================================================================
# Fixtures
# ===========================================================================

TEST_DATA_DIR = Path(__file__).resolve().parent.parent.parent / "test-data"


def _make_ground_truth(index: int = 0) -> GroundTruth:
    gt = GroundTruth()
    gt.timestamp.seconds = index
    gt.timestamp.nanos = index * 1000
    return gt


@pytest.fixture()
def tmp_dir():
    with tempfile.TemporaryDirectory() as d:
        yield Path(d)


# ===========================================================================
# Types and utilities
# ===========================================================================


class TestMessageType:
    def test_all_members(self):
        assert len(MessageType) == 11
        assert MessageType.GROUND_TRUTH.value == "GroundTruth"
        assert MessageType.UNKNOWN.value == "Unknown"

    def test_infer_from_filename(self):
        assert infer_message_type_from_filename("trace_gt_data.osi") == MessageType.GROUND_TRUTH
        assert infer_message_type_from_filename("trace_sv_data.osi") == MessageType.SENSOR_VIEW
        assert infer_message_type_from_filename("trace_sd_data.osi") == MessageType.SENSOR_DATA
        assert infer_message_type_from_filename("unknown.osi") == MessageType.UNKNOWN

    def test_parse_osi_trace_filename(self):
        result = parse_osi_trace_filename("20240101T120000Z_gt_3.7.0_4.25.0_100_myapp.osi")
        assert result is not None
        assert len(result) > 0

    def test_get_trace_file_format(self):
        assert get_trace_file_format(Path("file.osi")) == TraceFileFormat.SINGLE_CHANNEL
        assert get_trace_file_format(Path("file.mcap")) == TraceFileFormat.MULTI_CHANNEL
        assert get_trace_file_format(Path("file.txth")) == TraceFileFormat.SINGLE_CHANNEL

    def test_channel_specification(self):
        spec = ChannelSpecification(path=Path("test.mcap"))
        spec = spec.with_topic("ground_truth").with_message_type("GroundTruth")
        assert spec.topic == "ground_truth"
        assert spec.message_type == MessageType.GROUND_TRUTH


# ===========================================================================
# Single-channel trace reader/writer
# ===========================================================================


class TestSingleTraceFile:
    def test_write_and_read(self, tmp_dir: Path):
        path = tmp_dir / "test_gt.osi"
        messages = [_make_ground_truth(i) for i in range(5)]

        with SingleTraceWriter() as writer:
            assert writer.open(path)
            for msg in messages:
                assert writer.write_message(msg)
            assert writer.written_count == 5

        with SingleTraceReader() as reader:
            reader.set_message_type(MessageType.GROUND_TRUTH)
            assert reader.open(path)
            results = list(reader)
            assert len(results) == 5
            for i, r in enumerate(results):
                assert r.message_type == MessageType.GROUND_TRUTH
                assert r.message.timestamp.seconds == i

    def test_reject_wrong_extension(self, tmp_dir: Path):
        path = tmp_dir / "test.mcap"
        writer = SingleTraceWriter()
        assert not writer.open(path)

    def test_open_already_opened(self, tmp_dir: Path):
        path = tmp_dir / "test_gt.osi"
        writer = SingleTraceWriter()
        assert writer.open(path)
        assert not writer.open(path)
        writer.close()

    def test_read_truncated_header(self, tmp_dir: Path):
        path = tmp_dir / "truncated_gt.osi"
        path.write_bytes(b"\x05\x00")  # only 2 bytes of length header

        reader = SingleTraceReader()

        reader.set_message_type(MessageType.GROUND_TRUTH)
        assert reader.open(path)
        result = reader.read_message()
        assert result is not None
        assert result.status == ReadStatus.ERROR
        assert "Truncated length header" in result.error_message
        reader.close()

    def test_read_truncated_body(self, tmp_dir: Path):
        path = tmp_dir / "truncated_gt.osi"
        path.write_bytes(struct.pack("<I", 100) + b"\x00" * 10)

        reader = SingleTraceReader()

        reader.set_message_type(MessageType.GROUND_TRUTH)
        assert reader.open(path)
        result = reader.read_message()
        assert result is not None
        assert result.status == ReadStatus.ERROR
        assert "Truncated message body" in result.error_message
        reader.close()

    def test_empty_file(self, tmp_dir: Path):
        path = tmp_dir / "empty_gt.osi"
        path.write_bytes(b"")

        reader = SingleTraceReader()

        reader.set_message_type(MessageType.GROUND_TRUTH)
        assert reader.open(path)
        assert not reader.has_next()
        assert reader.read_message() is None
        reader.close()


# ===========================================================================
# Multi-channel trace reader/writer
# ===========================================================================


class TestMultiTraceFile:
    def test_write_and_read(self, tmp_dir: Path):
        path = tmp_dir / "test.mcap"
        messages = [_make_ground_truth(i) for i in range(3)]

        with MultiTraceWriter() as writer:
            assert writer.open(path)
            writer.add_channel("ground_truth", GroundTruth)
            for msg in messages:
                assert writer.write_message(msg, "ground_truth")
            assert writer.written_count == 3

        with MultiTraceReader() as reader:
            assert reader.open(path)
            results = list(reader)
            assert len(results) == 3
            for i, r in enumerate(results):
                assert r.message_type == MessageType.GROUND_TRUTH
                assert r.channel_name == "ground_truth"
                assert r.message.timestamp.seconds == i

    def test_auto_channel_creation(self, tmp_dir: Path):
        path = tmp_dir / "auto.mcap"
        gt = _make_ground_truth()

        with MultiTraceWriter() as writer:
            assert writer.open(path)
            assert writer.write_message(gt)

        with MultiTraceReader() as reader:
            assert reader.open(path)
            results = list(reader)
            assert len(results) == 1

    def test_multi_channel(self, tmp_dir: Path):
        path = tmp_dir / "multi.mcap"

        with MultiTraceWriter() as writer:
            assert writer.open(path)
            writer.add_channel("gt", GroundTruth)
            writer.add_channel("sv", SensorView)
            assert writer.write_message(_make_ground_truth(0), "gt")
            sv = SensorView()
            sv.timestamp.seconds = 1
            assert writer.write_message(sv, "sv")

        with MultiTraceReader() as reader:
            assert reader.open(path)
            results = list(reader)
            assert len(results) == 2
            types = {r.message_type for r in results}
            assert MessageType.GROUND_TRUTH in types
            assert MessageType.SENSOR_VIEW in types

    def test_open_already_opened(self, tmp_dir: Path):
        path = tmp_dir / "test.mcap"
        writer = MultiTraceWriter()
        assert writer.open(path)
        assert not writer.open(path)
        writer.close()

    def test_file_metadata(self, tmp_dir: Path):
        path = tmp_dir / "meta.mcap"
        with MultiTraceWriter() as writer:
            assert writer.open(path)
            writer.write_message(_make_ground_truth())

        with MultiTraceReader() as reader:
            assert reader.open(path)
            metadata = reader.get_file_metadata()
            assert any(m["name"] == "net.asam.osi.trace" for m in metadata)

    def test_get_available_topics(self, tmp_dir: Path):
        path = tmp_dir / "topics.mcap"
        with MultiTraceWriter() as writer:
            assert writer.open(path)
            writer.add_channel("ch1", GroundTruth)
            writer.add_channel("ch2", SensorView)
            writer.write_message(_make_ground_truth(), "ch1")

        with MultiTraceReader() as reader:
            assert reader.open(path)
            topics = reader.get_available_topics()
            assert "ch1" in topics
            assert "ch2" in topics

    def test_custom_channel_roundtrip_and_no_spurious_osi_metadata(self, tmp_dir: Path):
        """Test schematized + schema-less custom channels via MultiTraceWriter."""
        from mcap.reader import make_reader

        path = tmp_dir / "custom.mcap"
        schema_bytes = b'{"type": "object"}'
        with MultiTraceWriter() as writer:
            assert writer.open(path)
            channel_id = writer.add_custom_channel(
                "vehicle/status",
                "json",
                schema_name="vehicle.Status",
                schema_encoding="jsonschema",
                schema_data=schema_bytes,
                metadata={"source": "can"},
            )
            assert isinstance(channel_id, int)
            writer.add_custom_channel("vehicle/opaque", "application/octet-stream")
            assert writer.write_custom_message(
                "vehicle/status",
                b'{"speed": 50}',
                log_time=1_000_000_000,
                publish_time=0,
                sequence=7,
            )
            assert writer.write_custom_message("vehicle/opaque", b"raw", log_time=2_000_000_000)
            assert writer.written_count == 2

        with open(path, "rb") as f:
            reader = make_reader(f)
            summary = reader.get_summary()
            messages = list(reader.iter_messages())

        assert summary is not None
        assert summary.statistics is not None
        assert summary.statistics.message_count == 2
        assert len(summary.schemas) == 1
        assert len(messages) == 2

        schema0, ch0, msg0 = messages[0]
        assert schema0 is not None and schema0.name == "vehicle.Status"
        assert ch0.topic == "vehicle/status"
        assert ch0.metadata == {"source": "can"}
        assert msg0.data == b'{"speed": 50}'
        assert msg0.log_time == 1_000_000_000
        assert msg0.publish_time == 0
        assert msg0.sequence == 7

        schema1, ch1, msg1 = messages[1]
        assert schema1 is None
        assert ch1.topic == "vehicle/opaque"
        assert ch1.schema_id == 0
        assert msg1.data == b"raw"
        assert msg1.publish_time == 2_000_000_000
        assert msg1.sequence == 0

        # Custom-only file without explicit metadata must not emit net.asam.osi.trace
        with MultiTraceReader() as osi_reader:
            assert osi_reader.open(path)
            assert not any(m["name"] == "net.asam.osi.trace" for m in osi_reader.get_file_metadata())

    def test_custom_channel_validation_and_duplicates(self, tmp_dir: Path):
        writer = MultiTraceWriter()
        with pytest.raises(RuntimeError, match="not open"):
            writer.add_custom_channel("custom", "json")

        path = tmp_dir / "custom_dup.mcap"
        with MultiTraceWriter() as writer:
            assert writer.open(path)
            with pytest.raises(ValueError, match="Topic"):
                writer.add_custom_channel("", "json")
            with pytest.raises(ValueError, match="encoding"):
                writer.add_custom_channel("custom", "")
            with pytest.raises(ValueError, match="schema_name"):
                writer.add_custom_channel("custom", "json", schema_data=b"{}")
            with pytest.raises(ValueError, match="schema_encoding"):
                writer.add_custom_channel("custom", "json", schema_name="MySchema", schema_data=b"{}")
            with pytest.raises(TypeError, match="bytes-like"):
                writer.add_custom_channel("custom", "json", "S", "jsonschema", None)  # type: ignore[arg-type]
            with pytest.raises(TypeError, match="bytes-like"):
                writer.add_custom_channel("custom", "json", "S", "jsonschema", "{}")  # type: ignore[arg-type]
            with pytest.raises(TypeError, match="strings"):
                writer.add_custom_channel("custom", "json", metadata={"k": 123})  # type: ignore[dict-item]

            # bytearray and writable memoryview schema_data normalize cleanly and deduplicate
            writer.add_custom_channel("ba1", "json", "S", "jsonschema", bytearray(b'{"a":1}'))  # type: ignore[arg-type]
            writer.add_custom_channel("ba2", "json", "S", "jsonschema", memoryview(bytearray(b'{"a":1}')))  # type: ignore[arg-type]
            assert len(writer._custom_schema_cache) == 1

            writer.add_custom_channel("custom", "json")
            with pytest.raises(RuntimeError, match="already exists"):
                writer.add_custom_channel("custom", "json")
            with pytest.raises(RuntimeError, match="already exists"):
                writer.add_channel("custom", GroundTruth)

    def test_custom_channel_first_does_not_hijack_auto_osi_write(self, tmp_dir: Path):
        """Registering a custom channel first must not break auto OSI write or default open_channel."""
        from osi_utilities.api.channel_reader import open_channel

        path = tmp_dir / "custom_first.mcap"
        with MultiTraceWriter() as writer:
            assert writer.open(path)
            writer.add_custom_channel("vehicle/status", "json")
            assert writer.write_custom_message("vehicle/status", b'{"speed": 10}', log_time=1_000_000_000)
            assert writer.write_message(_make_ground_truth(2))
            assert writer.written_count == 2

        with MultiTraceReader(skip_incompatible_messages=True, log_incompatible_messages=False) as reader:
            assert reader.open(path)
            results = list(reader)
            assert len(results) == 1
            assert results[0].channel_name == "GroundTruth"
            assert results[0].message.timestamp.seconds == 2

        # open_channel without explicit topic must select the OSI channel, not the leading custom channel
        with open_channel(ChannelSpecification(path=path)) as ch:
            assert ch.get_channel_specification().topic == "GroundTruth"
            msgs = list(ch)
            assert len(msgs) == 1
            assert msgs[0].timestamp.seconds == 2

    def test_custom_and_osi_cross_method_guards(self, tmp_dir: Path):
        from mcap.reader import make_reader

        path = tmp_dir / "custom_guards.mcap"
        with MultiTraceWriter() as writer:
            assert writer.open(path)
            writer.add_channel("osi/gt", GroundTruth)
            writer.add_custom_channel("custom/json", "json")

            assert writer.write_custom_message("custom/json", b'{"ok":1}', log_time=1)
            assert not writer.write_message(_make_ground_truth(1), "custom/json")
            assert not writer.write_custom_message("osi/gt", b"{}", log_time=1)
            assert not writer.write_custom_message("nope", b"{}", log_time=1)
            assert not writer.write_custom_message("custom/json", b"{}", log_time=-1)
            assert not writer.write_custom_message("custom/json", b"{}", log_time=1, publish_time=-1)
            assert not writer.write_custom_message("custom/json", b"{}", log_time=1, sequence=-1)
            assert not writer.write_custom_message("custom/json", b"{}", log_time=1, sequence=2**32)
            assert not writer.write_custom_message("custom/json", b"{}", log_time=2**64)
            assert not writer.write_custom_message("custom/json", b"{}", log_time=1, publish_time=2**64)
            assert not writer.write_custom_message("custom/json", None, log_time=1)  # type: ignore[arg-type]
            assert writer.write_custom_message("custom/json", b'{"ok":2}', log_time=2)
            assert writer.written_count == 2

        # Invalid writes must never corrupt the chunk or desync statistics
        with open(path, "rb") as f:
            reader = make_reader(f)
            summary = reader.get_summary()
            msgs = [(m.log_time, m.data) for _, _, m in reader.iter_messages()]

        assert summary is not None
        assert summary.statistics is not None
        assert summary.statistics.message_count == 2
        assert msgs == [(1, b'{"ok":1}'), (2, b'{"ok":2}')]

    def test_custom_channel_with_osi_schema_name_not_misclassified(self, tmp_dir: Path):
        """Custom channels with an osi3.* schema name and non-protobuf encoding/schema are not OSI."""
        from osi_utilities.api.channel_reader import open_channel

        path = tmp_dir / "custom_osi_name.mcap"
        with MultiTraceWriter() as writer:
            assert writer.open(path)
            writer.add_custom_channel("gt/json", "json", "osi3.GroundTruth", "jsonschema", b'{"type":"object"}')
            writer.add_custom_channel(
                "gt/pb_jsonschema", "protobuf", "osi3.GroundTruth", "jsonschema", b'{"type":"object"}'
            )
            writer.add_custom_channel("gt/pb_empty_enc", "protobuf", "osi3.GroundTruth", "", b"")
            assert writer.write_custom_message("gt/json", b'{"timestamp":{"seconds":1}}', log_time=1)
            assert writer.write_custom_message("gt/pb_jsonschema", b"not_protobuf", log_time=2)
            assert writer.write_custom_message("gt/pb_empty_enc", b"", log_time=3)

        for mode in ("precompiled", "mcap-contained"):
            with MultiTraceReader(
                decoder_mode=mode,
                skip_incompatible_messages=True,
                log_incompatible_messages=False,
            ) as reader:
                assert reader.open(path)
                assert reader.get_message_type_for_topic("gt/json") is None
                assert reader.get_message_type_for_topic("gt/pb_jsonschema") is None
                assert reader.get_message_type_for_topic("gt/pb_empty_enc") is None
                assert reader.list_channel_specifications() == []
                assert list(reader) == []

            with MultiTraceReader(
                decoder_mode=mode,
                skip_incompatible_messages=False,
                log_incompatible_messages=False,
            ) as reader:
                assert reader.open(path)
                statuses = []
                while (res := reader.read_message()) is not None:
                    statuses.append(res.status)
                assert statuses == [ReadStatus.INCOMPATIBLE, ReadStatus.INCOMPATIBLE, ReadStatus.INCOMPATIBLE]

        with pytest.raises(ValueError, match="not an OSI-compatible channel"):
            open_channel(ChannelSpecification(path=path, topic="gt/json"))
        with pytest.raises(ValueError, match="No OSI-compatible channels"):
            open_channel(ChannelSpecification(path=path))

    def test_mixed_osi_and_custom_channels_readback_and_version_range(self, tmp_dir: Path):
        """Mixed OSI + schematized/schema-less custom channels read back cleanly and preserve OSI version range."""
        from mcap.reader import make_reader

        path = tmp_dir / "mixed.mcap"
        with MultiTraceWriter() as writer:
            assert writer.open(path)
            writer.add_channel("osi/gt", GroundTruth, {"net.asam.osi.trace.channel.osi_version": "3.6.1"})
            writer.add_custom_channel("lidar/front", "ros1", "sensor_msgs/PointCloud2", "ros1msg", b"Header h")
            writer.add_custom_channel("lidar/rear", "ros1", "sensor_msgs/PointCloud2", "ros1msg", b"Header h")
            writer.add_custom_channel("custom/opaque", "application/octet-stream")

            assert writer.write_message(_make_ground_truth(1), "osi/gt")
            assert writer.write_custom_message("lidar/front", b"f", log_time=1_100_000_000)
            assert writer.write_custom_message("lidar/rear", b"r", log_time=1_200_000_000)
            assert writer.write_custom_message("custom/opaque", b"o", log_time=1_300_000_000)
            assert writer.written_count == 4

        with open(path, "rb") as f:
            summary = make_reader(f).get_summary()

        assert summary is not None
        # 1 OSI schema + 1 deduplicated custom schema (opaque has schema_id=0)
        assert len(summary.schemas) == 2
        assert len(summary.channels) == 4

        with MultiTraceReader(skip_incompatible_messages=True, log_incompatible_messages=False) as reader:
            assert reader.open(path)
            osi_meta = [m for m in reader.get_file_metadata() if m["name"] == "net.asam.osi.trace"]
            assert len(osi_meta) == 1
            assert osi_meta[0]["data"]["min_osi_version"] == "3.6.1"
            assert osi_meta[0]["data"]["max_osi_version"] == "3.6.1"
            results = list(reader)
            assert len(results) == 1
            assert results[0].channel_name == "osi/gt"

        with MultiTraceReader(skip_incompatible_messages=False, log_incompatible_messages=False) as reader:
            assert reader.open(path)
            statuses: list[ReadStatus] = []
            while (res := reader.read_message()) is not None:
                statuses.append(res.status)
            assert statuses.count(ReadStatus.OK) == 1
            assert statuses.count(ReadStatus.INCOMPATIBLE) == 3


# ===========================================================================
# TXTH reader/writer
# ===========================================================================


class TestTXTHTraceFile:
    def test_write_and_read_single(self, tmp_dir: Path):
        path = tmp_dir / "test_gt.txth"
        gt = _make_ground_truth(42)

        with ProtobufTextFormatTraceWriter() as writer:
            assert writer.open(path)
            assert writer.write_message(gt)

        with ProtobufTextFormatTraceReader() as reader:
            reader.set_message_type(MessageType.GROUND_TRUTH)
            assert reader.open(path)
            results = list(reader)
            assert len(results) == 1
            assert results[0].message.timestamp.seconds == 42

    def test_reject_wrong_extension(self, tmp_dir: Path):
        path = tmp_dir / "test.osi"
        writer = ProtobufTextFormatTraceWriter()
        assert not writer.open(path)

    def test_open_already_opened(self, tmp_dir: Path):
        path = tmp_dir / "test_gt.txth"
        writer = ProtobufTextFormatTraceWriter()
        assert writer.open(path)
        assert not writer.open(path)
        writer.close()

    def test_write_and_read_multiple(self, tmp_dir: Path):
        path = tmp_dir / "multi_gt.txth"
        messages = [_make_ground_truth(i) for i in range(5)]
        with ProtobufTextFormatTraceWriter() as writer:
            assert writer.open(path)
            for msg in messages:
                assert writer.write_message(msg)
            assert writer.written_count == 5
        with ProtobufTextFormatTraceReader() as reader:
            reader.set_message_type(MessageType.GROUND_TRUTH)
            assert reader.open(path)
            results = list(reader)
            assert len(results) == 5
            for i, r in enumerate(results):
                assert r.message.timestamp.seconds == i

    def test_read_sensor_view(self, tmp_dir: Path):
        path = tmp_dir / "test_sv.txth"
        sv = SensorView()
        sv.timestamp.seconds = 10
        with ProtobufTextFormatTraceWriter() as writer:
            assert writer.open(path)
            assert writer.write_message(sv)
        with ProtobufTextFormatTraceReader() as reader:
            reader.set_message_type(MessageType.SENSOR_VIEW)
            assert reader.open(path)
            results = list(reader)
            assert len(results) == 1
            assert results[0].message_type == MessageType.SENSOR_VIEW
            assert results[0].message.timestamp.seconds == 10

    def test_open_nonexistent_file(self):
        reader = ProtobufTextFormatTraceReader()
        reader.set_message_type(MessageType.GROUND_TRUTH)
        assert not reader.open(Path("/nonexistent/path/file_gt.txth"))

    def test_open_unknown_type_from_filename(self, tmp_dir: Path):
        path = tmp_dir / "unknown.txth"
        path.write_text("", encoding="utf-8")
        reader = ProtobufTextFormatTraceReader()
        assert not reader.open(path)

    def test_read_empty_file(self, tmp_dir: Path):
        path = tmp_dir / "empty_gt.txth"
        path.write_text("", encoding="utf-8")
        reader = ProtobufTextFormatTraceReader()
        reader.set_message_type(MessageType.GROUND_TRUTH)
        assert reader.open(path)
        assert not reader.has_next()
        assert reader.read_message() is None
        reader.close()

    def test_write_to_closed_file(self, tmp_dir: Path):
        path = tmp_dir / "closed_gt.txth"
        writer = ProtobufTextFormatTraceWriter()
        writer.open(path)
        writer.close()
        assert not writer.write_message(_make_ground_truth())

    def test_close_and_reopen(self, tmp_dir: Path):
        path1 = tmp_dir / "first_gt.txth"
        path2 = tmp_dir / "second_gt.txth"
        writer = ProtobufTextFormatTraceWriter()
        writer.open(path1)
        writer.write_message(_make_ground_truth(1))
        writer.close()
        writer.open(path2)
        writer.write_message(_make_ground_truth(2))
        writer.close()
        with ProtobufTextFormatTraceReader() as r:
            r.set_message_type(MessageType.GROUND_TRUTH)
            r.open(path2)
            results = list(r)
            assert len(results) == 1
            assert results[0].message.timestamp.seconds == 2

    def test_open_with_explicit_message_type(self, tmp_dir: Path):
        """Opening with explicit type that matches content."""
        path = tmp_dir / "typed_gt.txth"
        with ProtobufTextFormatTraceWriter() as w:
            w.open(path)
            w.write_message(_make_ground_truth(7))
        with ProtobufTextFormatTraceReader() as reader:
            reader.set_message_type(MessageType.GROUND_TRUTH)
            reader.open(path)
            results = list(reader)
            assert len(results) == 1
            assert results[0].message_type == MessageType.GROUND_TRUTH


# ===========================================================================
# Factory and convenience
# ===========================================================================


class TestFactory:
    def test_unsupported_extension(self):
        with pytest.raises(ValueError, match="Unsupported"):
            create_reader("file.json")

    def test_open_trace_file_binary(self, tmp_dir: Path):
        path = tmp_dir / "factory_gt_data.osi"
        with SingleTraceWriter() as w:
            w.open(path)
            w.write_message(_make_ground_truth())

        reader = create_reader(path)
        configure_reader(reader, ChannelSpecification(path=path))
        assert reader.open(path)
        with reader:
            results = list(reader)
            assert len(results) == 1

    def test_open_trace_file_mcap(self, tmp_dir: Path):
        path = tmp_dir / "factory.mcap"
        with MultiTraceWriter() as w:
            w.open(path)
            w.write_message(_make_ground_truth())

        reader = create_reader(path)
        configure_reader(reader, ChannelSpecification(path=path))
        assert reader.open(path)
        with reader:
            results = list(reader)
            assert len(results) == 1

    def test_factory_creates_binary_reader(self, tmp_dir: Path):
        path = tmp_dir / "test_gt.osi"
        with SingleTraceWriter() as w:
            w.open(path)
            w.write_message(_make_ground_truth())
        reader = create_reader(path)
        assert isinstance(reader, SingleTraceReader)
        reader.close()

    def test_factory_creates_mcap_reader(self, tmp_dir: Path):
        path = tmp_dir / "test.mcap"
        with MultiTraceWriter() as w:
            w.open(path)
            w.write_message(_make_ground_truth())
        reader = create_reader(path)
        assert isinstance(reader, MultiTraceReader)
        reader.close()

    def test_factory_creates_txth_reader(self, tmp_dir: Path):
        path = tmp_dir / "test_gt.txth"
        with ProtobufTextFormatTraceWriter() as w:
            w.open(path)
            w.write_message(_make_ground_truth())
        reader = create_reader(path)
        assert isinstance(reader, ProtobufTextFormatTraceReader)
        reader.close()

    def test_factory_no_extension(self):
        with pytest.raises(ValueError, match="Unsupported"):
            create_reader("noextension")

    def test_factory_empty_path(self):
        with pytest.raises((ValueError, Exception)):
            create_reader("")

    def test_open_trace_file_txth(self, tmp_dir: Path):
        path = tmp_dir / "factory_gt_data.txth"
        with ProtobufTextFormatTraceWriter() as w:
            w.open(path)
            w.write_message(_make_ground_truth())
        reader = create_reader(path)
        configure_reader(reader, ChannelSpecification(path=path))
        assert reader.open(path)
        with reader:
            results = list(reader)
            assert len(results) == 1


# ===========================================================================
# Cross-language validation with test-data/
# ===========================================================================


def _is_lfs_pointer(path: Path) -> bool:
    """Check if a file is a Git LFS pointer (not actual content)."""
    prefix = b"version https://git-lfs.github.com/spec/v1"
    try:
        header = path.read_bytes()[: len(prefix)]
        return header.startswith(prefix)
    except (OSError, ValueError):
        return False


@pytest.mark.skipif(not TEST_DATA_DIR.exists(), reason="test-data/ not available")
class TestCrossLanguageValidation:
    def test_read_binary_5frames(self):
        path = TEST_DATA_DIR / "5frames_gt_esmini.osi"
        if not path.exists() or _is_lfs_pointer(path):
            pytest.skip("Test file not found or is LFS pointer")
        reader = create_reader(path)
        configure_reader(reader, ChannelSpecification(path=path))
        assert reader.open(path)
        with reader:
            results = list(reader)
            assert len(results) == 5
            for r in results:
                assert r.message_type == MessageType.GROUND_TRUTH

    def test_read_mcap_5frames(self):
        path = TEST_DATA_DIR / "5frames_gt_esmini.mcap"
        if not path.exists() or _is_lfs_pointer(path):
            pytest.skip("Test file not found or is LFS pointer")
        reader = create_reader(path)
        configure_reader(reader, ChannelSpecification(path=path))
        assert reader.open(path)
        with reader:
            results = list(reader)
            assert len(results) == 5
            for r in results:
                assert r.message_type == MessageType.GROUND_TRUTH

    def test_binary_mcap_content_match(self):
        osi_path = TEST_DATA_DIR / "5frames_gt_esmini.osi"
        mcap_path = TEST_DATA_DIR / "5frames_gt_esmini.mcap"
        if not osi_path.exists() or not mcap_path.exists() or _is_lfs_pointer(osi_path) or _is_lfs_pointer(mcap_path):
            pytest.skip("Test files not found or are LFS pointers")

        r = create_reader(osi_path)
        configure_reader(r, ChannelSpecification(path=osi_path))
        assert r.open(osi_path)
        with r:
            osi_msgs = [res.message for res in r]
        r = create_reader(mcap_path)
        configure_reader(r, ChannelSpecification(path=mcap_path))
        assert r.open(mcap_path)
        with r:
            mcap_msgs = [res.message for res in r]

        assert len(osi_msgs) == len(mcap_msgs)
        for osi_msg, mcap_msg in zip(osi_msgs, mcap_msgs):
            assert osi_msg.SerializeToString() == mcap_msg.SerializeToString()


# ===========================================================================
# NCAP parameterized fixture tests (mirrors C++ EsminiFixture_test.cpp)
# ===========================================================================

_NCAP_GT_FIXTURES = [
    ("ccrs_gt_ncap.osi", MessageType.GROUND_TRUTH),
    ("ccftap_gt_ncap.osi", MessageType.GROUND_TRUTH),
    ("cpna_gt_ncap.osi", MessageType.GROUND_TRUTH),
    ("cbla_gt_ncap.osi", MessageType.GROUND_TRUTH),
]

_NCAP_SV_FIXTURES = [
    ("ccrs_sv_ncap.osi", MessageType.SENSOR_VIEW),
    ("ccftap_sv_ncap.osi", MessageType.SENSOR_VIEW),
    ("cpna_sv_ncap.osi", MessageType.SENSOR_VIEW),
    ("cbla_sv_ncap.osi", MessageType.SENSOR_VIEW),
]


def _skip_if_lfs(path: Path) -> None:
    if not path.exists() or _is_lfs_pointer(path):
        pytest.skip(f"{path.name} not found or is LFS pointer")


@pytest.mark.skipif(not TEST_DATA_DIR.exists(), reason="test-data/ not available")
class TestNcapGroundTruth:
    """Parameterized NCAP GroundTruth tests — mirrors C++ NcapGroundTruthTest."""

    @pytest.mark.parametrize("filename,msg_type", _NCAP_GT_FIXTURES, ids=[f[0] for f in _NCAP_GT_FIXTURES])
    def test_read_all_frames(self, filename: str, msg_type: MessageType):
        path = TEST_DATA_DIR / filename
        _skip_if_lfs(path)
        with SingleTraceReader() as reader:
            reader.set_message_type(msg_type)
            assert reader.open(path)
            results = list(reader)
            assert len(results) > 0
            for r in results:
                assert r.message_type == msg_type

    @pytest.mark.parametrize("filename,msg_type", _NCAP_GT_FIXTURES, ids=[f[0] for f in _NCAP_GT_FIXTURES])
    def test_has_moving_objects(self, filename: str, msg_type: MessageType):
        path = TEST_DATA_DIR / filename
        _skip_if_lfs(path)
        with SingleTraceReader() as reader:
            reader.set_message_type(msg_type)
            assert reader.open(path)
            result = reader.read_message()
            assert result is not None
            assert len(result.message.moving_object) > 0

    @pytest.mark.parametrize("filename,msg_type", _NCAP_GT_FIXTURES, ids=[f[0] for f in _NCAP_GT_FIXTURES])
    def test_timestamps_increasing(self, filename: str, msg_type: MessageType):
        path = TEST_DATA_DIR / filename
        _skip_if_lfs(path)
        with SingleTraceReader() as reader:
            reader.set_message_type(msg_type)
            assert reader.open(path)
            results = list(reader)
            assert len(results) >= 2
            for i in range(1, len(results)):
                prev_ts = results[i - 1].message.timestamp
                curr_ts = results[i].message.timestamp
                prev_ns = prev_ts.seconds * 1_000_000_000 + prev_ts.nanos
                curr_ns = curr_ts.seconds * 1_000_000_000 + curr_ts.nanos
                assert curr_ns > prev_ns


@pytest.mark.skipif(not TEST_DATA_DIR.exists(), reason="test-data/ not available")
class TestNcapSensorView:
    """Parameterized NCAP SensorView tests — mirrors C++ NcapSensorViewTest."""

    @pytest.mark.parametrize("filename,msg_type", _NCAP_SV_FIXTURES, ids=[f[0] for f in _NCAP_SV_FIXTURES])
    def test_read_all_frames(self, filename: str, msg_type: MessageType):
        path = TEST_DATA_DIR / filename
        _skip_if_lfs(path)
        with SingleTraceReader() as reader:
            reader.set_message_type(msg_type)
            assert reader.open(path)
            results = list(reader)
            assert len(results) > 0
            for r in results:
                assert r.message_type == msg_type

    @pytest.mark.parametrize("filename,msg_type", _NCAP_SV_FIXTURES, ids=[f[0] for f in _NCAP_SV_FIXTURES])
    def test_contains_ground_truth(self, filename: str, msg_type: MessageType):
        path = TEST_DATA_DIR / filename
        _skip_if_lfs(path)
        with SingleTraceReader() as reader:
            reader.set_message_type(msg_type)
            assert reader.open(path)
            result = reader.read_message()
            assert result is not None
            assert result.message.HasField("global_ground_truth")

    @pytest.mark.parametrize("filename,msg_type", _NCAP_SV_FIXTURES, ids=[f[0] for f in _NCAP_SV_FIXTURES])
    def test_timestamp_matches_gt(self, filename: str, msg_type: MessageType):
        path = TEST_DATA_DIR / filename
        _skip_if_lfs(path)
        with SingleTraceReader() as reader:
            reader.set_message_type(msg_type)
            assert reader.open(path)
            result = reader.read_message()
            assert result is not None
            sv_ts = result.message.timestamp
            gt_ts = result.message.global_ground_truth.timestamp
            assert sv_ts.seconds == gt_ts.seconds
            assert sv_ts.nanos == gt_ts.nanos


@pytest.mark.skipif(not TEST_DATA_DIR.exists(), reason="test-data/ not available")
class TestNcapMcap:
    """NCAP MCAP format test — mirrors C++ NcapMcapTest."""

    def test_read_ccrs_mcap(self):
        path = TEST_DATA_DIR / "ccrs_gt_ncap.mcap"
        _skip_if_lfs(path)
        with MultiTraceReader() as reader:
            assert reader.open(path)
            results = list(reader)
            assert len(results) > 0
            for r in results:
                assert r.message_type == MessageType.GROUND_TRUTH


# ===========================================================================
# configure_reader_for_channels
# ===========================================================================


class TestConfigureReaderForChannels:
    def test_empty_specs(self):
        from osi_utilities.tracefile.configure import configure_reader_for_channels

        reader = MultiTraceReader()
        configure_reader_for_channels(reader, [])

    def test_single_spec(self, tmp_dir: Path):
        from osi_utilities.tracefile.configure import configure_reader_for_channels

        path = tmp_dir / "test.mcap"
        with MultiTraceWriter() as w:
            assert w.open(path)
            w.add_channel("gt", GroundTruth)
            w.write_message(_make_ground_truth(0), "gt")

        reader = MultiTraceReader()
        configure_reader_for_channels(
            reader,
            [ChannelSpecification(path=path, topic="gt", message_type=MessageType.GROUND_TRUTH)],
        )
        assert reader.open(path)
        messages = list(reader)
        assert len(messages) == 1
        reader.close()

    def test_conflicting_paths_raises(self):
        from osi_utilities.tracefile.configure import configure_reader_for_channels

        reader = MultiTraceReader()
        with pytest.raises(ValueError, match="same path"):
            configure_reader_for_channels(
                reader,
                [
                    ChannelSpecification(path=Path("file1.mcap"), topic="gt"),
                    ChannelSpecification(path=Path("file2.mcap"), topic="sv"),
                ],
            )

    def test_conflicting_message_types_raises(self):
        from osi_utilities.tracefile.configure import configure_reader_for_channels

        reader = MultiTraceReader()
        with pytest.raises(ValueError, match="Conflicting"):
            configure_reader_for_channels(
                reader,
                [
                    ChannelSpecification(path=Path("file.mcap"), topic="gt", message_type=MessageType.GROUND_TRUTH),
                    ChannelSpecification(path=Path("file.mcap"), topic="gt", message_type=MessageType.SENSOR_VIEW),
                ],
            )


# ===========================================================================
# Consistency: double-open guards, close state reset, re-exports
# ===========================================================================


class TestReaderDoubleOpenGuard:
    """Readers must refuse to open() when already open (F3)."""

    def test_single_reader_double_open_returns_false(self, tmp_path: Path):
        path = tmp_path / "trace_gt.osi"
        gt = _make_ground_truth()
        data = gt.SerializeToString()
        path.write_bytes(struct.pack("<I", len(data)) + data)

        reader = SingleTraceReader()
        reader.set_message_type(MessageType.GROUND_TRUTH)
        assert reader.open(path) is True
        assert reader.open(path) is False  # double-open blocked
        reader.close()

    def test_multi_reader_double_open_returns_false(self, tmp_path: Path):
        path = tmp_path / "trace.mcap"
        writer = MultiTraceWriter()
        assert writer.open(path, {"version": "1.0.0"})
        writer.add_channel("gt", GroundTruth, {})
        writer.write_message(_make_ground_truth(), "gt")
        writer.close()

        reader = MultiTraceReader()
        assert reader.open(path) is True
        assert reader.open(path) is False  # double-open blocked
        reader.close()

    def test_txth_reader_double_open_returns_false(self, tmp_path: Path):
        path = tmp_path / "trace_gt.txth"
        writer = ProtobufTextFormatTraceWriter()
        assert writer.open(path)
        writer.write_message(_make_ground_truth())
        writer.close()

        reader = ProtobufTextFormatTraceReader()
        reader.set_message_type(MessageType.GROUND_TRUTH)
        assert reader.open(path) is True
        assert reader.open(path) is False  # double-open blocked
        reader.close()

    def test_txth_reader_double_open_after_consuming_all(self, tmp_path: Path):
        """Guard must work even when buffer is empty after reading all messages."""
        path = tmp_path / "trace_gt.txth"
        writer = ProtobufTextFormatTraceWriter()
        assert writer.open(path)
        writer.write_message(_make_ground_truth())
        writer.close()

        reader = ProtobufTextFormatTraceReader()
        reader.set_message_type(MessageType.GROUND_TRUTH)
        assert reader.open(path) is True
        reader.read_message()  # consume only message — buffer now empty
        assert reader.open(path) is False  # must still block
        reader.close()


class TestTxthReaderCloseReset:
    """ProtobufTextFormatTraceReader.close() must fully reset state (F2)."""

    def test_close_resets_message_type_and_class(self, tmp_path: Path):
        path = tmp_path / "trace_gt.txth"
        writer = ProtobufTextFormatTraceWriter()
        assert writer.open(path)
        writer.write_message(_make_ground_truth())
        writer.close()

        reader = ProtobufTextFormatTraceReader()
        reader.set_message_type(MessageType.GROUND_TRUTH)
        assert reader.open(path) is True
        assert reader.message_type == MessageType.GROUND_TRUTH

        reader.close()
        assert reader.message_type == MessageType.UNKNOWN
        assert reader._message_class is None  # noqa: SLF001
        assert reader._has_next is False  # noqa: SLF001


class TestReExports:
    """Public re-exports must be accessible from top-level packages (F5-F7)."""

    def test_tracefile_exports_config_constants(self):
        from osi_utilities.tracefile import DEFAULT_CHUNK_SIZE, MAX_CHUNK_SIZE, MIN_CHUNK_SIZE

        assert DEFAULT_CHUNK_SIZE == 16 * 1024 * 1024
        assert MIN_CHUNK_SIZE == 1 * 1024 * 1024
        assert MAX_CHUNK_SIZE == 32 * 1024 * 1024

    def test_tracefile_exports_prepare_required_file_metadata(self):
        from osi_utilities.tracefile import prepare_required_file_metadata

        metadata = prepare_required_file_metadata()
        assert isinstance(metadata, dict)
        assert "version" in metadata

    def test_writers_exports_prepare_required_file_metadata(self):
        from osi_utilities.tracefile.writers import prepare_required_file_metadata

        metadata = prepare_required_file_metadata()
        assert isinstance(metadata, dict)

    def test_top_level_exports_filename_utilities(self):
        from osi_utilities import infer_message_type_from_filename, parse_osi_trace_filename

        assert infer_message_type_from_filename("trace_gt.osi") == MessageType.GROUND_TRUTH
        assert parse_osi_trace_filename("not_valid") == {}

    def test_top_level_exports_timestamp_functions(self):
        from osi_utilities import (
            nanoseconds_to_seconds,
            seconds_to_nanoseconds,
            timestamp_to_nanoseconds,
            timestamp_to_seconds,
        )

        assert nanoseconds_to_seconds(1_000_000_000) == 1.0
        assert seconds_to_nanoseconds(1.0) == 1_000_000_000
        # timestamp_to_* require protobuf messages; just verify they're callable
        assert callable(timestamp_to_nanoseconds)
        assert callable(timestamp_to_seconds)
