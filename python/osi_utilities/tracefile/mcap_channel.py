# SPDX-License-Identifier: MPL-2.0
# SPDX-FileCopyrightText: Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)

"""MCAP channel helper for writing OSI messages to an external MCAP writer."""

from __future__ import annotations

import logging

from google.protobuf.message import EncodeError, Message
from mcap.exceptions import McapError
from mcap.well_known import MessageEncoding
from mcap.writer import Writer as McapRawWriter

from osi_utilities.timestamp import timestamp_to_nanoseconds
from osi_utilities.tracefile._config import OSI_CHANNEL_PROTOBUF_VERSION_KEY
from osi_utilities.tracefile._mcap_utils import (
    build_file_descriptor_set,
    validate_custom_channel_args,
    validate_custom_message_args,
)
from osi_utilities.tracefile._osi_version import (
    ChannelOsiVersions,
    get_protobuf_version_string,
    validate_osi_channel_metadata,
    validate_string_metadata,
)

logger = logging.getLogger(__name__)


class MCAPChannel:
    """Helper for writing OSI messages to an external MCAP writer.

    Use this when you already have a ``mcap.writer.Writer`` instance and want
    to add OSI channels/messages to it. The caller writes the required
    ``net.asam.osi.trace`` file metadata itself.

    Usage::

        from mcap.writer import Writer
        with open("output.mcap", "wb") as f:
            writer = Writer(f)
            writer.start()
            channel = MCAPChannel(writer)
            channel.add_channel("ground_truth", GroundTruth)
            metadata = MCAPChannel.prepare_required_file_metadata()
            channel.fill_osi_version_range(metadata)
            writer.add_metadata("net.asam.osi.trace", metadata)
            channel.write_message(gt_msg, "ground_truth")
            writer.finish()
    """

    def __init__(self, mcap_writer: McapRawWriter) -> None:
        self._mcap_writer = mcap_writer
        self._channels: dict[str, int] = {}
        self._custom_channels: set[str] = set()
        self._schema_cache: dict[str, int] = {}
        self._custom_schema_cache: dict[tuple[str, str, bytes], int] = {}
        self._channel_osi_versions = ChannelOsiVersions()

    def add_channel(
        self,
        topic: str,
        message_class: type[Message],
        metadata: dict[str, str] | None = None,
    ) -> int:
        """Register an OSI channel with the external writer.

        Args:
            topic: Channel topic name.
            message_class: The protobuf message class.
            metadata: Optional channel metadata. ``net.asam.osi.trace.channel.osi_version``
                declares the OSI version of the channel's data; it defaults to the linked OSI
                library version.

        Returns:
            The channel ID.

        Raises:
            ValueError: If *topic* is empty or mandatory OSI channel metadata fields are
                missing or malformed.
            TypeError: If *metadata* is not a ``dict[str, str]``.
            RuntimeError: If *topic* is already registered on this helper.
        """
        if not topic:
            raise ValueError("Topic must not be empty")
        if topic in self._channels:
            raise RuntimeError(f"Channel '{topic}' already registered")

        channel_meta = validate_string_metadata(metadata, "channel metadata") if metadata is not None else {}
        ChannelOsiVersions.apply_default_label(channel_meta)
        if OSI_CHANNEL_PROTOBUF_VERSION_KEY not in channel_meta:
            channel_meta[OSI_CHANNEL_PROTOBUF_VERSION_KEY] = get_protobuf_version_string()
        validate_osi_channel_metadata(channel_meta)

        schema_name = f"osi3.{message_class.DESCRIPTOR.name}"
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
        self._channels[topic] = channel_id
        self._channel_osi_versions.register(topic, channel_meta)
        return channel_id

    def write_message(self, message: Message, topic: str) -> bool:
        """Write an OSI message to a registered channel.

        Args:
            message: The protobuf message.
            topic: The channel topic.

        Returns:
            True on success.
        """
        if topic not in self._channels:
            logger.error("Topic '%s' not registered", topic)
            return False
        if topic in self._custom_channels:
            logger.error("Topic '%s' is registered as a custom channel; use write_custom_message()", topic)
            return False

        try:
            data = message.SerializeToString()
            log_time = timestamp_to_nanoseconds(message)
            self._mcap_writer.add_message(
                channel_id=self._channels[topic],
                log_time=log_time,
                data=data,
                publish_time=log_time,
            )
            self._channel_osi_versions.check_message(topic, message)
            return True
        except (OSError, EncodeError) as e:
            logger.error("Failed to write message: %s", e)
            return False

    def fill_osi_version_range(self, metadata: dict[str, str]) -> None:
        """Set ``min/max_osi_version`` in ``metadata`` to the range of the registered channels' OSI versions.

        Leaves ``metadata`` unchanged if no channel has a parseable OSI version label.
        """
        self._channel_osi_versions.fill_range(metadata)

    @staticmethod
    def prepare_required_file_metadata() -> dict[str, str]:
        """Prepare required net.asam.osi.trace metadata (min/max_osi_version default to the OSI library version)."""
        from osi_utilities.tracefile.writers.multi import prepare_required_file_metadata

        return prepare_required_file_metadata()

    def add_custom_channel(
        self,
        topic: str,
        message_encoding: str,
        schema_name: str = "",
        schema_encoding: str = "",
        schema_data: bytes = b"",
        metadata: dict[str, str] | None = None,
    ) -> int:
        """Register a custom (non-OSI) channel on the external writer.

        When *schema_name*, *schema_encoding*, and *schema_data* are all empty, the
        channel is registered without a schema (MCAP ``schema_id == 0``). Schemas with
        identical ``(schema_name, schema_encoding, schema_data)`` are deduplicated.
        No OSI-channel metadata is auto-injected; *metadata* is passed verbatim.

        Note:
            Duplicate-topic detection only covers channels registered through this
            :class:`MCAPChannel` instance, not channels registered directly on the
            external writer.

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
            RuntimeError: If *topic* is already registered on this helper.
        """
        normalized_schema_data, channel_meta = validate_custom_channel_args(
            topic, message_encoding, schema_name, schema_encoding, schema_data, metadata
        )
        if topic in self._channels:
            raise RuntimeError(f"Channel '{topic}' already registered")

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
        self._channels[topic] = channel_id
        self._custom_channels.add(topic)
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
        if not topic or topic not in self._channels:
            logger.error("Topic '%s' not registered", topic)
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
                channel_id=self._channels[topic],
                log_time=log_time,
                data=payload,
                publish_time=effective_publish_time,
                sequence=sequence,
            )
            return True
        except (OSError, McapError) as e:
            logger.error("Failed to write custom message to topic '%s': %s", topic, e)
            return False
