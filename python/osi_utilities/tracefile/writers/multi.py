# SPDX-License-Identifier: MPL-2.0
# SPDX-FileCopyrightText: Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)

"""MCAP trace file writer with OSI-compliant metadata support.

Writes OSI trace files in the MCAP container format with multi-channel support,
schema registration via FileDescriptorSet, and OSI metadata validation.
"""

from __future__ import annotations

import logging
from datetime import UTC, datetime
from pathlib import Path
from typing import IO

from google.protobuf.message import EncodeError, Message
from mcap.exceptions import McapError
from mcap.well_known import MessageEncoding
from mcap.writer import CompressionType
from mcap.writer import Writer as McapRawWriter

from osi_utilities.timestamp import timestamp_to_nanoseconds
from osi_utilities.tracefile._config import (
    DEFAULT_CHUNK_SIZE,
    MAX_CHUNK_SIZE,
    MIN_CHUNK_SIZE,
    OSI_CHANNEL_OSI_VERSION_KEY,
    OSI_CHANNEL_PROTOBUF_VERSION_KEY,
    OSI_CHANNEL_RECOMMENDED_METADATA_KEYS,
    OSI_TRACE_FILE_SPEC_VERSION,
    OSI_TRACE_METADATA_NAME,
    OSI_TRACE_RECOMMENDED_METADATA_KEYS,
)
from osi_utilities.tracefile._mcap_utils import (
    build_file_descriptor_set,
    validate_custom_channel_args,
    validate_custom_message_args,
)
from osi_utilities.tracefile._osi_version import (
    ChannelOsiVersions,
    format_osi_version,
    get_message_osi_version,
    get_osi_library_version,
    get_protobuf_version_string,
    normalize_osi_version_string,
    validate_osi_channel_metadata,
    validate_osi_file_metadata,
    validate_string_metadata,
)
from osi_utilities.tracefile.writers.base import TraceWriter

logger = logging.getLogger(__name__)

_COMPRESSION_MAP: dict[str, CompressionType] = {
    "none": CompressionType.NONE,
    "lz4": CompressionType.LZ4,
    "zstd": CompressionType.ZSTD,
}
# Backwards-compatible private aliases.
_normalize_osi_version_string = normalize_osi_version_string
_get_osi_library_version = get_osi_library_version
_get_message_osi_version = get_message_osi_version


def prepare_required_file_metadata() -> dict[str, str]:
    """Prepare the required 'net.asam.osi.trace' metadata with default values.

    ``version`` is the OSI trace-file *format* version implemented by this library
    (:data:`OSI_TRACE_FILE_SPEC_VERSION`, normalized to ``major.minor.patch``).
    ``min_osi_version`` / ``max_osi_version`` default to the linked OSI library version
    (``""`` if ``osi3`` is not importable), which is also the default channel
    ``osi_version``. :class:`MultiTraceWriter` narrows them at close to the range of its
    channels' OSI versions; with an external writer use
    :meth:`~osi_utilities.tracefile.MCAPChannel.fill_osi_version_range`.
    """
    osi_version = get_osi_library_version() or ""
    protobuf_version = get_protobuf_version_string()
    return {
        "version": normalize_osi_version_string(OSI_TRACE_FILE_SPEC_VERSION),
        "min_osi_version": osi_version,
        "max_osi_version": osi_version,
        "min_protobuf_version": protobuf_version,
        "max_protobuf_version": protobuf_version,
        "creation_time": datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ"),
    }


def _log_missing_recommended_file_metadata(metadata: dict[str, str]) -> None:
    """Log missing recommended net.asam.osi.trace metadata keys."""
    missing_recommended = sorted(OSI_TRACE_RECOMMENDED_METADATA_KEYS - metadata.keys())
    if missing_recommended:
        logger.info("Missing recommended 'net.asam.osi.trace' metadata: %s", ", ".join(missing_recommended))


def _log_missing_recommended_channel_metadata(metadata: dict[str, str]) -> None:
    """Log missing recommended net.asam.osi.trace.channel metadata keys."""
    missing_recommended = sorted(OSI_CHANNEL_RECOMMENDED_METADATA_KEYS - metadata.keys())
    if missing_recommended:
        logger.info("Missing recommended channel metadata: %s", ", ".join(missing_recommended))


class MultiTraceWriter(TraceWriter):
    """Writer for multi-channel OSI trace files (.mcap).

    Supports multi-channel writing with schema registration,
    OSI-compliant file/channel metadata, and FileDescriptorSet-based schemas.
    """

    def __init__(self) -> None:
        self._file: IO[bytes] | None = None
        self._mcap_writer: McapRawWriter | None = None
        self._path: Path | None = None
        self._active_channels: dict[str, int] = {}  # topic -> channel_id
        self._osi_channels: set[str] = set()
        self._custom_channels: set[str] = set()
        self._channel_metadata: dict[str, dict[str, str]] = {}
        self._schema_cache: dict[str, int] = {}  # schema_name -> schema_id
        self._custom_schema_cache: dict[tuple[str, str, bytes], int] = {}
        self._written_count = 0
        # The net.asam.osi.trace record is buffered at open() and written at close(),
        # once the OSI versions of all channels are known.
        self._pending_file_metadata: dict[str, str] | None = None
        self._explicit_file_metadata = False
        self._channel_osi_versions = ChannelOsiVersions()

    def open(  # type: ignore[override]
        self,
        path: Path,
        metadata: dict[str, str] | None = None,
        *,
        compression: str | None = None,
        chunk_size: int | None = None,
    ) -> bool:
        """Open an MCAP file for writing.

        Args:
            path: Path to the output file. Must have .mcap extension.
            metadata: Optional net.asam.osi.trace file metadata. If None, default metadata is used.
            compression: Compression algorithm — ``"none"``, ``"lz4"``, or ``"zstd"``.
                If *None*, the mcap library default is used.
            chunk_size: Chunk size in bytes. Must be between ``MIN_CHUNK_SIZE`` and ``MAX_CHUNK_SIZE``.
                If *None*, ``DEFAULT_CHUNK_SIZE`` is used.

        Returns:
            True on success, False on failure.
        """
        if self._file is not None:
            logger.error("Opening file '%s', writer has already a file opened", path)
            return False

        if path.suffix.lower() != ".mcap":
            logger.error("MCAP files must have .mcap extension, got '%s'", path.suffix)
            return False

        if compression is not None:
            compression_lower = compression.lower()
            if compression_lower not in _COMPRESSION_MAP:
                logger.error(
                    "Invalid compression '%s'. Must be one of: %s",
                    compression,
                    ", ".join(_COMPRESSION_MAP),
                )
                return False
            mcap_compression = _COMPRESSION_MAP[compression_lower]
        else:
            mcap_compression = None

        effective_chunk_size = chunk_size if chunk_size is not None else DEFAULT_CHUNK_SIZE
        if effective_chunk_size < MIN_CHUNK_SIZE or effective_chunk_size > MAX_CHUNK_SIZE:
            logger.error(
                "chunk_size %d out of range [%d, %d]",
                effective_chunk_size,
                MIN_CHUNK_SIZE,
                MAX_CHUNK_SIZE,
            )
            return False

        if metadata is not None:
            try:
                file_metadata = validate_osi_file_metadata(metadata)
            except (TypeError, ValueError) as exc:
                logger.error("Invalid '%s' metadata: %s", OSI_TRACE_METADATA_NAME, exc)
                return False
        else:
            file_metadata = prepare_required_file_metadata()
        _log_missing_recommended_file_metadata(file_metadata)

        try:
            self._file = open(path, "wb")  # noqa: SIM115
            writer_kwargs: dict[str, object] = {"chunk_size": effective_chunk_size}
            if mcap_compression is not None:
                writer_kwargs["compression"] = mcap_compression
            self._mcap_writer = McapRawWriter(self._file, **writer_kwargs)  # type: ignore[arg-type]
            self._mcap_writer.start(library="osi-utilities-python")
            self._path = path

            # Defer writing the net.asam.osi.trace record until close(): min/max_osi_version
            # are filled from the OSI versions of all channels.
            self._pending_file_metadata = file_metadata
            self._explicit_file_metadata = metadata is not None
            self._osi_channels.clear()
            self._custom_channels.clear()
            self._custom_schema_cache.clear()
            self._channel_osi_versions.clear()

            self._written_count = 0
            return True
        except (OSError, McapError) as e:
            logger.error("Failed to open MCAP file '%s' for writing: %s", path, e)
            if self._file is not None:
                self._file.close()
                self._file = None
            return False

    def add_channel(
        self,
        topic: str,
        message_class: type[Message],
        metadata: dict[str, str] | None = None,
    ) -> int:
        """Register an OSI channel with schema.

        Args:
            topic: Channel topic name.
            message_class: The protobuf message class for this channel.
            metadata: Optional channel metadata dict. ``net.asam.osi.trace.channel.osi_version``
                declares the OSI version of the channel's data; it defaults to the linked OSI
                library version.

        Returns:
            The channel ID.

        Raises:
            ValueError: If *topic* is empty or mandatory OSI channel metadata fields are
                missing or malformed.
            TypeError: If *metadata* is not a ``dict[str, str]``.
            RuntimeError: If writer is not open or topic already exists.
        """
        if self._mcap_writer is None:
            raise RuntimeError("Writer is not open")
        if not topic:
            raise ValueError("Topic must not be empty")
        if topic in self._active_channels:
            raise RuntimeError(f"Channel with topic '{topic}' already exists")

        channel_meta = validate_string_metadata(metadata, "channel metadata") if metadata is not None else {}
        ChannelOsiVersions.apply_default_label(channel_meta)
        if OSI_CHANNEL_PROTOBUF_VERSION_KEY not in channel_meta:
            channel_meta[OSI_CHANNEL_PROTOBUF_VERSION_KEY] = get_protobuf_version_string()
        validate_osi_channel_metadata(channel_meta)
        _log_missing_recommended_channel_metadata(channel_meta)

        schema_name = f"osi3.{message_class.DESCRIPTOR.name}"

        # Reuse schema if already registered
        if schema_name not in self._schema_cache:
            fds = build_file_descriptor_set(message_class)
            schema_id = self._mcap_writer.register_schema(
                name=schema_name,
                encoding=MessageEncoding.Protobuf,
                data=fds.SerializeToString(),
            )
            self._schema_cache[schema_name] = schema_id

        channel_id = self._mcap_writer.register_channel(
            topic=topic,
            message_encoding=MessageEncoding.Protobuf,
            schema_id=self._schema_cache[schema_name],
            metadata=channel_meta,
        )
        self._active_channels[topic] = channel_id
        self._osi_channels.add(topic)
        self._channel_metadata[topic] = channel_meta
        self._channel_osi_versions.register(topic, channel_meta)
        return channel_id

    def write_message(self, message: Message, topic: str = "") -> bool:
        """Write a protobuf message to the specified topic channel.

        If no OSI channels are registered, auto-creates one using the message type, labelled
        with the message's embedded OSI ``InterfaceVersion`` (or the linked OSI library
        version if it carries none). A warning is logged (once per channel) if a message's
        ``InterfaceVersion`` differs from its channel's OSI version label.

        Args:
            message: The protobuf message to write.
            topic: The channel topic. If empty and only one OSI channel exists, uses that channel.

        Returns:
            True on success, False on failure.
        """
        if self._mcap_writer is None:
            logger.error("Writer is not open")
            return False

        # Auto-create OSI channel if no OSI channels exist yet
        if not self._osi_channels:
            auto_topic = topic or message.DESCRIPTOR.name
            if auto_topic in self._custom_channels:
                logger.error("Topic '%s' is registered as a custom channel; use write_custom_message()", auto_topic)
                return False
            message_version = get_message_osi_version(message)
            auto_metadata = None
            if message_version is not None:
                auto_metadata = {OSI_CHANNEL_OSI_VERSION_KEY: format_osi_version(message_version)}
            self.add_channel(auto_topic, type(message), auto_metadata)
            topic = auto_topic

        # Default to single OSI channel if topic not specified
        if not topic and len(self._osi_channels) == 1:
            topic = next(iter(self._osi_channels))

        if topic in self._custom_channels:
            logger.error("Topic '%s' is registered as a custom channel; use write_custom_message()", topic)
            return False

        if topic not in self._osi_channels:
            logger.error("Topic '%s' not found. Available OSI channels: %s", topic, sorted(self._osi_channels))
            return False

        try:
            data = message.SerializeToString()
            log_time = timestamp_to_nanoseconds(message)
            self._mcap_writer.add_message(
                channel_id=self._active_channels[topic],
                log_time=log_time,
                data=data,
                publish_time=log_time,
            )
            self._channel_osi_versions.check_message(topic, message)
            self._written_count += 1
            return True
        except (OSError, EncodeError, McapError) as e:
            logger.error("Failed to write message to topic '%s': %s", topic, e)
            return False

    def _finalize_file_metadata(self) -> None:
        """Write the buffered net.asam.osi.trace record, filling min/max_osi_version.

        ``min_osi_version`` / ``max_osi_version`` span the OSI version labels of all
        OSI channels, so every OSI channel lies within the file range. If only custom
        channels were registered and no explicit file metadata was passed to
        :meth:`open`, the ``net.asam.osi.trace`` record is omitted because the OSI
        specification requires at least one OSI channel.
        """
        if self._mcap_writer is None or self._pending_file_metadata is None:
            return
        if not self._explicit_file_metadata and not self._osi_channels and self._custom_channels:
            logger.warning(
                "Closing MCAP file with custom channels only (no OSI channels); omitting '%s' metadata",
                OSI_TRACE_METADATA_NAME,
            )
            self._pending_file_metadata = None
            return
        metadata = self._pending_file_metadata
        self._channel_osi_versions.fill_range(metadata)
        if not metadata.get("min_osi_version") or not metadata.get("max_osi_version"):
            library_version = get_osi_library_version()
            if library_version is not None:
                metadata["min_osi_version"] = metadata.get("min_osi_version") or library_version
                metadata["max_osi_version"] = metadata.get("max_osi_version") or library_version
        self._mcap_writer.add_metadata(name=OSI_TRACE_METADATA_NAME, data=metadata)
        self._pending_file_metadata = None

    def add_file_metadata(self, name: str, data: dict[str, str]) -> bool:
        """Add file-level metadata.

        When *name* is ``"net.asam.osi.trace"``, the record is validated against the OSI
        trace file specification and buffered for writing at :meth:`close` (unless explicit
        ``net.asam.osi.trace`` metadata was already supplied, in which case ``False`` is
        returned).

        Args:
            name: Metadata entry name.
            data: Key-value metadata pairs.

        Returns:
            True on success, False if the writer is not open or validation fails.
        """
        if self._mcap_writer is None:
            return False
        if name == OSI_TRACE_METADATA_NAME:
            if self._explicit_file_metadata:
                logger.error("Cannot add '%s' metadata record, it was already added", OSI_TRACE_METADATA_NAME)
                return False
            try:
                validated = validate_osi_file_metadata(data)
            except (TypeError, ValueError) as exc:
                logger.error("Invalid '%s' metadata: %s", OSI_TRACE_METADATA_NAME, exc)
                return False
            _log_missing_recommended_file_metadata(validated)
            self._pending_file_metadata = validated
            self._explicit_file_metadata = True
            return True
        try:
            validated = validate_string_metadata(data, "file metadata")
        except TypeError as exc:
            logger.error("Invalid file metadata '%s': %s", name, exc)
            return False
        self._mcap_writer.add_metadata(name=name, data=validated)
        return True

    def close(self) -> None:
        """Finalize and close the MCAP file."""
        try:
            if self._mcap_writer is not None:
                self._finalize_file_metadata()
                self._mcap_writer.finish()
                logger.info(
                    "Wrote %d messages to channels [%s] in '%s'",
                    self._written_count,
                    ", ".join(self._active_channels.keys()),
                    self._path,
                )
        finally:
            self._mcap_writer = None
            if self._file is not None:
                try:
                    self._file.close()
                except OSError:
                    logger.debug("Error closing MCAP file handle", exc_info=True)
                self._file = None
            self._active_channels.clear()
            self._osi_channels.clear()
            self._custom_channels.clear()
            self._channel_metadata.clear()
            self._schema_cache.clear()
            self._custom_schema_cache.clear()
            self._pending_file_metadata = None
            self._explicit_file_metadata = False
            self._channel_osi_versions.clear()

    @property
    def written_count(self) -> int:
        return self._written_count

    def add_custom_channel(
        self,
        topic: str,
        message_encoding: str,
        schema_name: str = "",
        schema_encoding: str = "",
        schema_data: bytes = b"",
        metadata: dict[str, str] | None = None,
    ) -> int:
        """Register a custom (non-OSI) channel alongside OSI channels.

        Use this to add channels that carry non-OSI data (e.g. ROS messages, JSON
        telemetry, or OSI additional data channels) in the same MCAP file.

        When *schema_name*, *schema_encoding*, and *schema_data* are all empty, the
        channel is registered without a schema (MCAP ``schema_id == 0``). Schemas with
        identical ``(schema_name, schema_encoding, schema_data)`` are deduplicated.
        No OSI-channel metadata is auto-injected; *metadata* is passed verbatim.

        Args:
            topic: Unique channel topic name (must not be empty).
            message_encoding: Message encoding (e.g. ``"json"``, ``"ros1"``, ``"protobuf"``).
            schema_name: Optional schema name (e.g. ``"sensor_msgs/PointCloud2"``).
            schema_encoding: Optional schema encoding (e.g. ``"ros1msg"``, ``"jsonschema"``).
            schema_data: Optional serialized schema definition bytes.
            metadata: Optional channel metadata dict passed verbatim.

        Returns:
            The channel ID.

        Raises:
            ValueError: If *topic* or *message_encoding* is empty, if *schema_name*
                is empty while *schema_encoding* or *schema_data* is provided, or if
                *schema_encoding* is empty while *schema_data* is non-empty.
            TypeError: If *schema_data* is not bytes-like or *metadata* keys/values
                are not strings.
            RuntimeError: If writer is not open or *topic* already exists.
        """
        if self._mcap_writer is None:
            raise RuntimeError("Writer is not open")
        normalized_schema_data, channel_meta = validate_custom_channel_args(
            topic, message_encoding, schema_name, schema_encoding, schema_data, metadata
        )
        if topic in self._active_channels:
            raise RuntimeError(f"Channel with topic '{topic}' already exists")

        schema_id = 0
        if schema_name:
            schema_key = (schema_name, schema_encoding, normalized_schema_data)
            if schema_key not in self._custom_schema_cache:
                self._custom_schema_cache[schema_key] = self._mcap_writer.register_schema(
                    name=schema_name,
                    encoding=schema_encoding,
                    data=normalized_schema_data,
                )
            schema_id = self._custom_schema_cache[schema_key]

        channel_id = self._mcap_writer.register_channel(
            topic=topic,
            message_encoding=message_encoding,
            schema_id=schema_id,
            metadata=channel_meta,
        )
        self._active_channels[topic] = channel_id
        self._custom_channels.add(topic)
        self._channel_metadata[topic] = channel_meta
        return channel_id

    def write_custom_message(
        self,
        topic: str,
        data: bytes,
        log_time: int,
        publish_time: int | None = None,
        sequence: int = 0,
    ) -> bool:
        """Write raw bytes to a registered custom (non-OSI) channel.

        Args:
            topic: The custom channel topic (must have been registered via
                :meth:`add_custom_channel`).
            data: Serialized message bytes.
            log_time: Message log timestamp in nanoseconds (uint64).
            publish_time: Optional publish timestamp in nanoseconds (uint64).
                Defaults to *log_time* when *None*.
            sequence: Optional message sequence number (uint32, defaults to 0).

        Returns:
            True on success, False on failure.
        """
        if self._mcap_writer is None:
            logger.error("Writer is not open")
            return False

        if not topic or topic not in self._active_channels:
            logger.error("Topic '%s' not found. Available: %s", topic, list(self._active_channels.keys()))
            return False

        if topic not in self._custom_channels:
            logger.error("Topic '%s' is registered as an OSI channel; use write_message()", topic)
            return False

        try:
            payload, effective_publish_time = validate_custom_message_args(data, log_time, publish_time, sequence)
        except (TypeError, ValueError) as e:
            logger.error("Invalid custom message arguments for topic '%s': %s", topic, e)
            return False

        try:
            self._mcap_writer.add_message(
                channel_id=self._active_channels[topic],
                log_time=log_time,
                data=payload,
                publish_time=effective_publish_time,
                sequence=sequence,
            )
            self._written_count += 1
            return True
        except (OSError, McapError) as e:
            logger.error("Failed to write custom message to topic '%s': %s", topic, e)
            return False
