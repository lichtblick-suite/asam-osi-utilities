# SPDX-License-Identifier: MPL-2.0
# SPDX-FileCopyrightText: Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)

"""OSI version helpers for trace file metadata.

Every OSI channel carries an OSI version label (``net.asam.osi.trace.channel.osi_version``).
The file's ``min_osi_version`` / ``max_osi_version`` span exactly these labels, so a channel
can never fall outside the file range.
"""

from __future__ import annotations

import logging
import re

import google.protobuf
from google.protobuf.message import Message

from osi_utilities.tracefile._config import (
    OSI_CHANNEL_OSI_VERSION_KEY,
    OSI_CHANNEL_PROTOBUF_VERSION_KEY,
    OSI_TRACE_REQUIRED_METADATA_KEYS,
)

logger = logging.getLogger(__name__)

OsiVersion = tuple[int, int, int]

_SEMVER_CORE_RE = re.compile(r"^\s*(\d+)\.(\d+)\.(\d+)")
_STRICT_VERSION_RE = re.compile(r"^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$")
_TRACE_FORMAT_VERSION_RE = re.compile(
    r"^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)"
    r"(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?"
    r"(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?$"
)
_XSD_DATETIME_STAMP_RE = re.compile(
    r"^-?([1-9][0-9]{3,}|0[0-9]{3})-(0[1-9]|1[0-2])-(0[1-9]|[12][0-9]|3[01])"
    r"T(([01][0-9]|2[0-3]):[0-5][0-9]:[0-5][0-9](\.[0-9]+)?|(24:00:00(\.0+)?))"
    r"(Z|(\+|-)((0[0-9]|1[0-3]):[0-5][0-9]|14:00))$"
)


def parse_osi_version(version: str) -> OsiVersion | None:
    """Parse the numeric ``major.minor.patch`` core of a version string, ignoring any suffix."""
    match = _SEMVER_CORE_RE.match(version)
    return (int(match.group(1)), int(match.group(2)), int(match.group(3))) if match else None


def parse_strict_version(version: str) -> OsiVersion | None:
    """Strictly parse a ``major.minor.patch`` version string per the OSI trace file specification.

    Rejects leading/trailing whitespace, leading zeros (e.g. ``"03.8.0"``), and suffixes.
    """
    match = _STRICT_VERSION_RE.fullmatch(version)
    return (int(match.group(1)), int(match.group(2)), int(match.group(3))) if match else None


def normalize_and_validate_trace_format_version(version: str) -> str | None:
    """Validate and normalize a ``net.asam.osi.trace`` format ``version`` string.

    Accepts strict ``major.minor.patch`` or a SemVer string with pre-release/build metadata
    (e.g. ``"3.8.0-rc1"``, ``"3.9.0-alpha.2+build.7"``) and returns ``major.minor.patch``.
    Returns ``None`` for malformed values.
    """
    match = _TRACE_FORMAT_VERSION_RE.fullmatch(version)
    return f"{match.group(1)}.{match.group(2)}.{match.group(3)}" if match else None


def is_valid_xsd_datetime_stamp(value: str) -> bool:
    """Return True if *value* matches the OSI spec XML Schema ``dateTimeStamp`` lexical space."""
    return _XSD_DATETIME_STAMP_RE.fullmatch(value) is not None


def get_protobuf_version_string() -> str:
    """Return the installed protobuf version normalized to ``major.minor.patch``."""
    return normalize_osi_version_string(google.protobuf.__version__)


def validate_string_metadata(metadata: dict[str, str], label: str = "metadata") -> dict[str, str]:
    """Validate that *metadata* is a ``dict[str, str]`` and return a shallow copy."""
    if not isinstance(metadata, dict):
        raise TypeError(f"{label} must be a dict[str, str], got {type(metadata).__name__}")
    validated: dict[str, str] = {}
    for key, value in metadata.items():
        if not isinstance(key, str) or not isinstance(value, str):
            raise TypeError(f"{label} keys and values must be str, got ({type(key).__name__}, {type(value).__name__})")
        validated[key] = value
    return validated


def validate_osi_channel_metadata(metadata: dict[str, str]) -> dict[str, str]:
    """Validate mandatory OSI channel metadata fields against the OSI trace file specification.

    Ensures ``net.asam.osi.trace.channel.osi_version`` and
    ``net.asam.osi.trace.channel.protobuf_version`` are present and strictly match
    ``major.minor.patch``.
    """
    validated = validate_string_metadata(metadata, "channel metadata")
    for key in (OSI_CHANNEL_OSI_VERSION_KEY, OSI_CHANNEL_PROTOBUF_VERSION_KEY):
        if key not in validated:
            raise ValueError(f"Missing required OSI channel metadata field '{key}'")
        if parse_strict_version(validated[key]) is None:
            raise ValueError(
                f"Invalid OSI channel metadata field '{key}': '{validated[key]}' (expected major.minor.patch)"
            )
    return validated


def validate_osi_file_metadata(metadata: dict[str, str]) -> dict[str, str]:
    """Validate mandatory fields (and normative timestamp fields, if present) of ``net.asam.osi.trace``.

    Returns a shallow copy with ``version`` normalized to ``major.minor.patch``.

    Raises:
        TypeError: If *metadata* is not a ``dict[str, str]``.
        ValueError: If any mandatory field is missing/malformed, ``min > max``, or
            ``zero_time`` / ``creation_time`` (when present) is not a valid XSD ``dateTimeStamp``.
    """
    validated = validate_string_metadata(metadata, "file metadata")
    missing = sorted(OSI_TRACE_REQUIRED_METADATA_KEYS - validated.keys())
    if missing:
        raise ValueError(f"Missing required 'net.asam.osi.trace' metadata field(s): {', '.join(missing)}")

    normalized_version = normalize_and_validate_trace_format_version(validated["version"])
    if normalized_version is None:
        raise ValueError(f"Invalid 'version': '{validated['version']}' (expected major.minor.patch)")

    min_osi = parse_strict_version(validated["min_osi_version"])
    if min_osi is None:
        raise ValueError(f"Invalid 'min_osi_version': '{validated['min_osi_version']}' (expected major.minor.patch)")
    max_osi = parse_strict_version(validated["max_osi_version"])
    if max_osi is None:
        raise ValueError(f"Invalid 'max_osi_version': '{validated['max_osi_version']}' (expected major.minor.patch)")
    if min_osi > max_osi:
        raise ValueError(
            f"'min_osi_version' ({validated['min_osi_version']}) must not exceed "
            f"'max_osi_version' ({validated['max_osi_version']})"
        )

    min_pb = parse_strict_version(validated["min_protobuf_version"])
    if min_pb is None:
        raise ValueError(
            f"Invalid 'min_protobuf_version': '{validated['min_protobuf_version']}' (expected major.minor.patch)"
        )
    max_pb = parse_strict_version(validated["max_protobuf_version"])
    if max_pb is None:
        raise ValueError(
            f"Invalid 'max_protobuf_version': '{validated['max_protobuf_version']}' (expected major.minor.patch)"
        )
    if min_pb > max_pb:
        raise ValueError(
            f"'min_protobuf_version' ({validated['min_protobuf_version']}) must not exceed "
            f"'max_protobuf_version' ({validated['max_protobuf_version']})"
        )

    for time_field in ("zero_time", "creation_time"):
        if time_field in validated and not is_valid_xsd_datetime_stamp(validated[time_field]):
            raise ValueError(
                f"Invalid '{time_field}': '{validated[time_field]}' "
                "(expected ISO 8601 XML Schema dateTimeStamp with timezone)"
            )

    validated["version"] = normalized_version
    return validated


def format_osi_version(version: OsiVersion) -> str:
    """Format an OSI version triple as ``major.minor.patch``."""
    return "{}.{}.{}".format(*version)


def normalize_osi_version_string(version: str) -> str:
    """Return the strict ``major.minor.patch`` core of a version string.

    The OSI trace metadata version fields must be ``major.minor.patch``; any
    pre-release/build suffix (e.g. ``"3.8.0-rc1"`` -> ``"3.8.0"``) is stripped so the
    emitted value stays spec-conformant across release-candidate cycles. The input is
    returned unchanged if it does not start with a numeric ``major.minor.patch``.
    """
    parsed = parse_osi_version(version)
    return format_osi_version(parsed) if parsed is not None else version


def get_osi_library_version() -> str | None:
    """Best-effort OSI interface (schema) version from the linked ``osi3`` library.

    Returns ``None`` if ``osi3`` is not importable (the import is intentionally lazy so the
    writers do not hard-depend on it).
    """
    try:
        from osi3 import osi_version_pb2
    except (ImportError, ModuleNotFoundError):
        logger.warning("osi3 is not importable; cannot determine the OSI library version for trace metadata")
        return None
    interface_version = osi_version_pb2.DESCRIPTOR.GetOptions().Extensions[osi_version_pb2.current_interface_version]
    return f"{interface_version.version_major}.{interface_version.version_minor}.{interface_version.version_patch}"


def get_message_osi_version(message: Message) -> OsiVersion | None:
    """Extract the embedded OSI ``InterfaceVersion`` from a top-level OSI message.

    Returns ``(major, minor, patch)`` if the message carries a populated, OSI-shaped
    ``version`` field, otherwise ``None`` (no ``version`` field, it is not a singular
    ``InterfaceVersion`` submessage, it is unset, or it is the meaningless all-zero
    default). Mirrors the C++ ``GetMessageOsiVersion`` guards so that writing a non-OSI
    message that merely happens to carry a differently-shaped ``version`` field cannot
    crash the writer.
    """
    field = message.DESCRIPTOR.fields_by_name.get("version")
    if field is None or field.is_repeated or field.message_type is None:
        return None
    try:
        if not message.HasField("version"):
            return None
    except ValueError:
        return None
    version = message.version
    components = (
        getattr(version, "version_major", 0),
        getattr(version, "version_minor", 0),
        getattr(version, "version_patch", 0),
    )
    if not all(isinstance(component, int) for component in components):
        return None
    return None if components == (0, 0, 0) else components


class ChannelOsiVersions:
    """Tracks the OSI version label of each OSI channel of a trace file."""

    def __init__(self) -> None:
        self._labels: dict[str, OsiVersion | None] = {}
        self._mismatch_reported: set[str] = set()

    @staticmethod
    def apply_default_label(channel_metadata: dict[str, str]) -> None:
        """Default the channel's OSI version label to the linked OSI library version (in-place)."""
        if OSI_CHANNEL_OSI_VERSION_KEY not in channel_metadata:
            library_version = get_osi_library_version()
            if library_version is not None:
                channel_metadata[OSI_CHANNEL_OSI_VERSION_KEY] = library_version

    def register(self, topic: str, channel_metadata: dict[str, str]) -> None:
        """Record the OSI version label of a successfully registered channel."""
        label = channel_metadata.get(OSI_CHANNEL_OSI_VERSION_KEY)
        self._labels[topic] = parse_osi_version(label) if label else None

    def check_message(self, topic: str, message: Message) -> None:
        """Warn (once per channel) if the message's ``InterfaceVersion`` differs from the channel label."""
        label = self._labels.get(topic)
        if label is None or topic in self._mismatch_reported:
            return
        message_version = get_message_osi_version(message)
        if message_version is not None and message_version != label:
            logger.warning(
                "Message on topic '%s' has OSI version %s but the channel is labelled %s",
                topic,
                format_osi_version(message_version),
                format_osi_version(label),
            )
            self._mismatch_reported.add(topic)

    def fill_range(self, metadata: dict[str, str]) -> None:
        """Set ``min/max_osi_version`` to the range of the channel labels.

        Leaves ``metadata`` unchanged if no channel has a parseable label.
        """
        labels = [label for label in self._labels.values() if label is not None]
        if labels:
            metadata["min_osi_version"] = format_osi_version(min(labels))
            metadata["max_osi_version"] = format_osi_version(max(labels))

    def clear(self) -> None:
        self._labels.clear()
        self._mismatch_reported.clear()
