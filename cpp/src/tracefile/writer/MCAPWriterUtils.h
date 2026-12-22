//
// Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)
// SPDX-License-Identifier: MPL-2.0
//

#ifndef OSIUTILITIES_TRACEFILE_WRITER_MCAPWRITERUTILS_H_
#define OSIUTILITIES_TRACEFILE_WRITER_MCAPWRITERUTILS_H_

#include <google/protobuf/descriptor.h>
#include <google/protobuf/descriptor.pb.h>
#include <google/protobuf/message.h>
#include <google/protobuf/stubs/common.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <mcap/mcap.hpp>
#include <optional>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "osi_version.pb.h"

namespace osi3::mcap_utils {

/**
 * @brief Recursively adds all file descriptor dependencies to a FileDescriptorSet
 * @param fd_set The FileDescriptorSet to populate
 * @param files Set of already-added file names (for deduplication)
 * @param file_descriptor The file descriptor to process
 */
inline void AddFileDescriptorDependencies(google::protobuf::FileDescriptorSet& fd_set, std::unordered_set<std::string>& files,
                                          const google::protobuf::FileDescriptor* file_descriptor) {
    for (int i = 0; i < file_descriptor->dependency_count(); ++i) {
        const auto* dep = file_descriptor->dependency(i);
        if (auto [_, inserted] = files.insert(std::string(dep->name())); !inserted) {
            continue;
        }
        AddFileDescriptorDependencies(fd_set, files, file_descriptor->dependency(i));
    }
    file_descriptor->CopyTo(fd_set.add_file());
}

/**
 * @brief Creates a serialized FileDescriptorSet for MCAP schema registration
 *
 * Returns a serialized google::protobuf::FileDescriptorSet containing
 * the necessary FileDescriptor's to describe the given message descriptor.
 *
 * @param descriptor The protobuf message descriptor
 * @return Serialized FileDescriptorSet as string
 * @throws std::runtime_error if serialization fails
 */
inline auto CreateSerializedFileDescriptorSet(const google::protobuf::Descriptor* descriptor) -> std::string {
    std::unordered_set<std::string> files;
    google::protobuf::FileDescriptorSet fd_set;
    AddFileDescriptorDependencies(fd_set, files, descriptor->file());
    std::string result;
    if (!fd_set.SerializeToString(&result)) {
        throw std::runtime_error("ERROR: Failed to serialize FileDescriptorSet");
    }
    return result;
}

/**
 * @brief Returns the current OSI version as a string (e.g., "3.8.0")
 * @return OSI version string
 */
inline auto GetOsiVersionString() -> std::string {
    const auto osi_version = osi3::InterfaceVersion::descriptor()->file()->options().GetExtension(osi3::current_interface_version);
    return std::to_string(osi_version.version_major()) + "." + std::to_string(osi_version.version_minor()) + "." + std::to_string(osi_version.version_patch());
}

/**
 * @brief Returns the current protobuf version as a string
 * @return Protobuf version string
 */
inline auto GetProtobufVersionString() -> std::string { return google::protobuf::internal::VersionString(GOOGLE_PROTOBUF_VERSION); }

/** @brief OSI version as ``{major, minor, patch}``; compares numerically (``3.10.0 > 3.9.0``). */
using OsiVersion = std::array<uint32_t, 3>;

/**
 * @brief Parses the numeric ``major.minor.patch`` core of a version string.
 *
 * Any pre-release/build suffix is ignored (``"3.8.0-rc1"`` -> ``{3, 8, 0}``).
 *
 * @param version The version string to parse
 * @return The parsed version, or ``std::nullopt`` if it has no numeric ``major.minor.patch`` core
 */
inline auto ParseOsiVersion(const std::string& version) -> std::optional<OsiVersion> {
    static const std::regex kVersionCoreRegex(R"(^\s*(\d+)\.(\d+)\.(\d+))");
    std::smatch match;
    if (!std::regex_search(version, match, kVersionCoreRegex)) {
        return std::nullopt;
    }
    try {
        return OsiVersion{static_cast<uint32_t>(std::stoul(match[1].str())), static_cast<uint32_t>(std::stoul(match[2].str())), static_cast<uint32_t>(std::stoul(match[3].str()))};
    } catch (const std::out_of_range&) {
        return std::nullopt;
    }
}

/** @brief Formats an OSI version triple as a ``major.minor.patch`` string. */
inline auto OsiVersionToString(const OsiVersion& version) -> std::string {
    return std::to_string(version[0]) + "." + std::to_string(version[1]) + "." + std::to_string(version[2]);
}

/** @brief Parses a single unsigned 32-bit version component, returning ``std::nullopt`` on overflow or invalid input. */
inline auto TryParseUint32Component(const std::string& token) -> std::optional<uint32_t> {
    try {
        const auto value = std::stoull(token);
        if (value > std::numeric_limits<uint32_t>::max()) {
            return std::nullopt;
        }
        return static_cast<uint32_t>(value);
    } catch (const std::out_of_range&) {
        return std::nullopt;
    } catch (const std::invalid_argument&) {
        return std::nullopt;
    }
}

/**
 * @brief Strictly parses a ``major.minor.patch`` version string per the OSI trace file specification.
 *
 * Rejects leading/trailing whitespace, leading zeros (e.g. ``"03.8.0"``), pre-release/build suffixes,
 * and components overflowing ``uint32_t``.
 *
 * @param version The version string to validate and parse
 * @return The parsed version triple, or ``std::nullopt`` if malformed
 */
inline auto ParseStrictVersion(const std::string& version) -> std::optional<OsiVersion> {
    static const std::regex kStrictVersionRegex(R"((0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*))");
    std::smatch match;
    if (!std::regex_match(version, match, kStrictVersionRegex)) {
        return std::nullopt;
    }
    const auto major = TryParseUint32Component(match[1].str());
    const auto minor = TryParseUint32Component(match[2].str());
    const auto patch = TryParseUint32Component(match[3].str());
    if (!major.has_value() || !minor.has_value() || !patch.has_value()) {
        return std::nullopt;
    }
    return OsiVersion{*major, *minor, *patch};
}

/**
 * @brief Validates and normalizes a ``net.asam.osi.trace`` format ``version`` string.
 *
 * Accepts strict ``major.minor.patch`` or a valid SemVer string with pre-release/build
 * metadata (e.g. ``"3.8.0-rc1"``, ``"3.9.0-alpha.2+build.7"``) and returns the normalized
 * ``major.minor.patch`` core. Returns ``std::nullopt`` for malformed values.
 */
inline auto NormalizeAndValidateTraceFormatVersion(const std::string& version) -> std::optional<std::string> {
    static const std::regex kTraceFormatVersionRegex(
        R"((0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?)");
    std::smatch match;
    if (!std::regex_match(version, match, kTraceFormatVersionRegex)) {
        return std::nullopt;
    }
    const auto major = TryParseUint32Component(match[1].str());
    const auto minor = TryParseUint32Component(match[2].str());
    const auto patch = TryParseUint32Component(match[3].str());
    if (!major.has_value() || !minor.has_value() || !patch.has_value()) {
        return std::nullopt;
    }
    return OsiVersionToString(OsiVersion{*major, *minor, *patch});
}

/**
 * @brief Checks whether a timestamp string conforms to the OSI spec XML Schema ``dateTimeStamp`` lexical space.
 *
 * Used for ``zero_time`` and ``creation_time`` in ``net.asam.osi.trace`` metadata.
 */
inline auto IsValidXsdDateTimeStamp(const std::string& value) -> bool {
    static const std::regex kXsdDateTimeStampRegex(R"(-?([1-9][0-9]{3,}|0[0-9]{3})-(0[1-9]|1[0-2])-(0[1-9]|[12][0-9]|3[01]))"
                                                   R"(T(([01][0-9]|2[0-3]):[0-5][0-9]:[0-5][0-9](\.[0-9]+)?|(24:00:00(\.0+)?)))"
                                                   R"((Z|(\+|-)((0[0-9]|1[0-3]):[0-5][0-9]|14:00)))");
    return std::regex_match(value, kXsdDateTimeStampRegex);
}

/**
 * @brief Normalizes a version string to a strict ``major.minor.patch`` core.
 *
 * The OSI trace metadata version fields must be ``major.minor.patch``; any
 * pre-release/build suffix (e.g. ``"3.8.0-rc1"`` -> ``"3.8.0"``) is stripped so the emitted
 * value stays spec-conformant across release-candidate cycles. The input is returned
 * unchanged if it does not start with a numeric ``major.minor.patch``.
 *
 * @param version The version string to normalize
 * @return The ``major.minor.patch`` core, or the original string if it has no numeric core
 */
inline auto NormalizeOsiVersionString(const std::string& version) -> std::string {
    const auto parsed = ParseOsiVersion(version);
    return parsed.has_value() ? OsiVersionToString(*parsed) : version;
}

/**
 * @brief Extracts the embedded OSI ``InterfaceVersion`` from a top-level OSI message.
 *
 * Uses protobuf reflection to read the singular ``version`` message field that all OSI
 * top-level messages carry. Returns ``std::nullopt`` when the message has no such field,
 * it is unset, or it is the meaningless all-zero default (which OSI itself documents as an
 * unset/legacy version).
 *
 * @param message The top-level OSI protobuf message
 * @return ``{major, minor, patch}`` if a usable version is present, otherwise ``std::nullopt``
 */
inline auto GetMessageOsiVersion(const google::protobuf::Message& message) -> std::optional<OsiVersion> {
    const auto* descriptor = message.GetDescriptor();
    const auto* version_field = descriptor->FindFieldByName("version");
    if (version_field == nullptr || version_field->is_repeated() || version_field->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE) {
        return std::nullopt;
    }
    const auto* reflection = message.GetReflection();
    if (!reflection->HasField(message, version_field)) {
        return std::nullopt;
    }
    const auto& version_message = reflection->GetMessage(message, version_field);
    const auto* version_descriptor = version_message.GetDescriptor();
    const auto* version_reflection = version_message.GetReflection();
    const auto read_component = [&](const char* name) -> uint32_t {
        const auto* component_field = version_descriptor->FindFieldByName(name);
        if (component_field == nullptr || component_field->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_UINT32) {
            return 0U;
        }
        return version_reflection->GetUInt32(version_message, component_field);
    };
    const OsiVersion triple = {read_component("version_major"), read_component("version_minor"), read_component("version_patch")};
    if (triple[0] == 0U && triple[1] == 0U && triple[2] == 0U) {
        return std::nullopt;
    }
    return triple;
}

/**
 * @brief Helper function that returns the current time as a formatted string
 * @return Current timestamp as string in ISO 8601 format with Z suffix
 *
 * This helper function is intended to be used when creating metadata entries
 * that require timestamps, particularly for the OSI-specification mandatory metadata.
 */
inline auto GetCurrentTimeAsString() -> std::string {
    const auto now = std::chrono::system_clock::now();
    const auto now_in_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    const auto timer = std::chrono::system_clock::to_time_t(now);
    std::tm utc_time_structure{};
#ifdef _WIN32
    gmtime_s(&utc_time_structure, &timer);
#else
    gmtime_r(&timer, &utc_time_structure);
#endif
    std::ostringstream oss;
    oss << std::put_time(&utc_time_structure, "%Y-%m-%dT%H:%M:%S");
    oss << '.' << std::setfill('0') << std::setw(1) << (now_in_ms.count() / 100);
    oss << "Z";
    return oss.str();
}

/**
 * @brief Prepares the required (by OSI spec) metadata for MCAP trace files
 *
 * This function initializes and populates an mcap::Metadata object with information
 * specific to the OSI trace format. The metadata includes details about the OSI version
 * and protobuf version.
 *
 * @param trace_file_spec_version The OSI trace file specification version string
 * @return mcap::Metadata Object containing the necessary metadata for OSI compliance
 */
inline auto PrepareRequiredFileMetadata(const std::string& trace_file_spec_version) -> mcap::Metadata {
    mcap::Metadata metadata;
    metadata.name = "net.asam.osi.trace";

    // "version" is the OSI trace-file *format* version. min/max_osi_version default to the
    // linked OSI library version, which is also the default channel osi_version; once the
    // channels are known, MCAPTraceFileChannel::FillOsiVersionRange() narrows them to the
    // channels' actual OSI versions.
    const auto osi_version_string = GetOsiVersionString();
    metadata.metadata["version"] = NormalizeOsiVersionString(trace_file_spec_version);
    metadata.metadata["min_osi_version"] = osi_version_string;
    metadata.metadata["max_osi_version"] = osi_version_string;
    metadata.metadata["min_protobuf_version"] = GetProtobufVersionString();
    metadata.metadata["max_protobuf_version"] = GetProtobufVersionString();

    return metadata;
}

/** @brief Channel metadata key holding the OSI version of the channel's data */
inline constexpr const char* kChannelOsiVersionKey = "net.asam.osi.trace.channel.osi_version";

/** @brief Channel metadata key holding the protobuf version used to create the channel's data */
inline constexpr const char* kChannelProtobufVersionKey = "net.asam.osi.trace.channel.protobuf_version";

/**
 * @brief Adds OSI-required metadata to channel metadata map
 *
 * Adds net.asam.osi.trace.channel.osi_version and protobuf_version
 * if not already present.
 *
 * @param channel_metadata The metadata map to populate (modified in place)
 */
inline void AddOsiChannelMetadata(std::unordered_map<std::string, std::string>& channel_metadata) {
    if (channel_metadata.find(kChannelOsiVersionKey) == channel_metadata.end()) {
        channel_metadata[kChannelOsiVersionKey] = GetOsiVersionString();
    }
    if (channel_metadata.find(kChannelProtobufVersionKey) == channel_metadata.end()) {
        channel_metadata[kChannelProtobufVersionKey] = GetProtobufVersionString();
    }
}

/**
 * @brief Validates mandatory OSI channel metadata fields against the OSI trace file specification.
 *
 * Ensures ``net.asam.osi.trace.channel.osi_version`` and ``net.asam.osi.trace.channel.protobuf_version``
 * are present and strictly match ``major.minor.patch``.
 *
 * @param channel_metadata The channel metadata map to validate
 * @throws std::invalid_argument if a mandatory field is missing or malformed
 */
inline void ValidateOsiChannelMetadata(const std::unordered_map<std::string, std::string>& channel_metadata) {
    for (const char* key : {kChannelOsiVersionKey, kChannelProtobufVersionKey}) {
        const auto it = channel_metadata.find(key);
        if (it == channel_metadata.end()) {
            throw std::invalid_argument(std::string("Missing required OSI channel metadata field '") + key + "'");
        }
        if (!ParseStrictVersion(it->second).has_value()) {
            throw std::invalid_argument(std::string("Invalid OSI channel metadata field '") + key + "': '" + it->second + "' (expected major.minor.patch)");
        }
    }
}

/**
 * @brief Validates mandatory fields (and normative timestamp fields, if present) of a ``net.asam.osi.trace`` record.
 *
 * Checks that ``version``, ``min_osi_version``, ``max_osi_version``, ``min_protobuf_version``, and
 * ``max_protobuf_version`` are present and conform to ``major.minor.patch`` (allowing SemVer pre-release/build
 * suffixes on ``version`` which are normalized to ``major.minor.patch``), that ``min <= max`` for both version
 * ranges, and that optional ``zero_time`` / ``creation_time`` entries (if present) match the OSI XML Schema
 * ``dateTimeStamp`` format. Mutates ``metadata["version"]`` only if all checks succeed.
 *
 * @param metadata The ``net.asam.osi.trace`` key-value map (``version`` normalized in-place on success)
 * @param error_message Populated with a human-readable error description when returning ``false``
 * @return ``true`` if valid, ``false`` otherwise
 */
inline auto ValidateAndNormalizeOsiFileMetadata(std::unordered_map<std::string, std::string>& metadata, std::string& error_message) -> bool {
    constexpr std::array<const char*, 5> kRequiredFields = {"version", "min_osi_version", "max_osi_version", "min_protobuf_version", "max_protobuf_version"};
    for (const char* field : kRequiredFields) {
        if (metadata.find(field) == metadata.end()) {
            error_message = std::string("missing required field '") + field + "'";
            return false;
        }
    }

    const auto normalized_version = NormalizeAndValidateTraceFormatVersion(metadata.at("version"));
    if (!normalized_version.has_value()) {
        error_message = "invalid 'version': '" + metadata.at("version") + "' (expected major.minor.patch)";
        return false;
    }

    const auto min_osi = ParseStrictVersion(metadata.at("min_osi_version"));
    if (!min_osi.has_value()) {
        error_message = "invalid 'min_osi_version': '" + metadata.at("min_osi_version") + "' (expected major.minor.patch)";
        return false;
    }
    const auto max_osi = ParseStrictVersion(metadata.at("max_osi_version"));
    if (!max_osi.has_value()) {
        error_message = "invalid 'max_osi_version': '" + metadata.at("max_osi_version") + "' (expected major.minor.patch)";
        return false;
    }
    if (*min_osi > *max_osi) {
        error_message = "'min_osi_version' (" + metadata.at("min_osi_version") + ") must not exceed 'max_osi_version' (" + metadata.at("max_osi_version") + ")";
        return false;
    }

    const auto min_protobuf = ParseStrictVersion(metadata.at("min_protobuf_version"));
    if (!min_protobuf.has_value()) {
        error_message = "invalid 'min_protobuf_version': '" + metadata.at("min_protobuf_version") + "' (expected major.minor.patch)";
        return false;
    }
    const auto max_protobuf = ParseStrictVersion(metadata.at("max_protobuf_version"));
    if (!max_protobuf.has_value()) {
        error_message = "invalid 'max_protobuf_version': '" + metadata.at("max_protobuf_version") + "' (expected major.minor.patch)";
        return false;
    }
    if (*min_protobuf > *max_protobuf) {
        error_message = "'min_protobuf_version' (" + metadata.at("min_protobuf_version") + ") must not exceed 'max_protobuf_version' (" + metadata.at("max_protobuf_version") + ")";
        return false;
    }

    for (const char* time_field : {"zero_time", "creation_time"}) {
        if (const auto it = metadata.find(time_field); it != metadata.end() && !IsValidXsdDateTimeStamp(it->second)) {
            error_message = std::string("invalid '") + time_field + "': '" + it->second + "' (expected ISO 8601 XML Schema dateTimeStamp with timezone)";
            return false;
        }
    }

    metadata["version"] = *normalized_version;
    return true;
}

}  // namespace osi3::mcap_utils

#endif  // OSIUTILITIES_TRACEFILE_WRITER_MCAPWRITERUTILS_H_
