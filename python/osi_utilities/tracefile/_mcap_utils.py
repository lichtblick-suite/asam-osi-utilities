# SPDX-License-Identifier: MPL-2.0
# SPDX-FileCopyrightText: Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)

"""Shared MCAP utility functions for OSI trace file writing.

Internal helpers used by both MultiTraceWriter and MCAPChannel
to avoid code duplication.
"""

from __future__ import annotations

from collections.abc import Mapping

from google.protobuf.descriptor import FileDescriptor
from google.protobuf.descriptor_pb2 import FileDescriptorSet
from google.protobuf.message import Message

MAX_UINT32 = (1 << 32) - 1
MAX_UINT64 = (1 << 64) - 1


def _is_strict_int(value: object) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def validate_custom_channel_args(
    topic: str,
    message_encoding: str,
    schema_name: str,
    schema_encoding: str,
    schema_data: bytes | bytearray | memoryview,
    metadata: Mapping[str, str] | None,
) -> tuple[bytes, dict[str, str]]:
    """Validate and normalize arguments for custom MCAP channel registration.

    Validates all inputs before touching the underlying MCAP writer so invalid
    calls cannot leave corrupted schema or channel records behind.
    """
    if not isinstance(topic, str) or not topic:
        raise ValueError("Topic must not be empty")
    if not isinstance(message_encoding, str) or not message_encoding:
        raise ValueError("Message encoding must not be empty")
    if not isinstance(schema_name, str):
        raise TypeError("schema_name must be a str")
    if not isinstance(schema_encoding, str):
        raise TypeError("schema_encoding must be a str")
    if not isinstance(schema_data, (bytes, bytearray, memoryview)):
        raise TypeError("schema_data must be a bytes-like object")

    normalized_schema_data = schema_data if isinstance(schema_data, bytes) else bytes(schema_data)

    if not schema_name and (schema_encoding or normalized_schema_data):
        raise ValueError("schema_name must not be empty when schema_encoding or schema_data is provided")
    if not schema_encoding and normalized_schema_data:
        raise ValueError("schema_encoding must not be empty when schema_data is provided")

    channel_meta: dict[str, str] = {}
    if metadata is not None:
        if not isinstance(metadata, Mapping):
            raise TypeError("metadata must be a mapping of str to str")
        for key, value in metadata.items():
            if not isinstance(key, str) or not isinstance(value, str):
                raise TypeError("Channel metadata keys and values must be strings")
            channel_meta[key] = value

    return normalized_schema_data, channel_meta


def validate_custom_message_args(
    data: bytes | bytearray | memoryview,
    log_time: int,
    publish_time: int | None,
    sequence: int,
) -> tuple[bytes, int]:
    """Validate and normalize payload, timestamps, and sequence for a custom message.

    Checks uint64 timestamp bounds, uint32 sequence bounds, and bytes-like data
    before invoking the underlying MCAP writer so failed calls never write
    partial records into an active chunk.
    """
    if not isinstance(data, (bytes, bytearray, memoryview)):
        raise TypeError("data must be a bytes-like object")
    if not _is_strict_int(log_time) or log_time < 0 or log_time > MAX_UINT64:
        raise ValueError(f"log_time must be an integer in [0, {MAX_UINT64}]")

    effective_publish_time = log_time if publish_time is None else publish_time
    if not _is_strict_int(effective_publish_time) or effective_publish_time < 0 or effective_publish_time > MAX_UINT64:
        raise ValueError(f"publish_time must be an integer in [0, {MAX_UINT64}]")

    if not _is_strict_int(sequence) or sequence < 0 or sequence > MAX_UINT32:
        raise ValueError(f"sequence must be an integer in [0, {MAX_UINT32}]")

    payload = data if isinstance(data, bytes) else bytes(data)
    return payload, effective_publish_time


def build_file_descriptor_set(message_class: type[Message]) -> FileDescriptorSet:
    """Build a FileDescriptorSet for a protobuf message class, including all dependencies."""
    fds = FileDescriptorSet()
    seen: set[str] = set()

    def _append(fd: FileDescriptor) -> None:
        if fd.name in seen:
            return
        seen.add(fd.name)
        for dep in fd.dependencies:
            _append(dep)
        fd.CopyToProto(fds.file.add())

    _append(message_class.DESCRIPTOR.file)
    return fds


def extract_timestamp_ns(message: Message) -> int:
    """Extract timestamp in nanoseconds from an OSI message.

    .. deprecated::
        Use :func:`osi_utilities.timestamp.timestamp_to_nanoseconds` instead.
    """
    from osi_utilities.timestamp import timestamp_to_nanoseconds

    return timestamp_to_nanoseconds(message)
