//
// Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)
// SPDX-License-Identifier: MPL-2.0
//

#ifndef OSIUTILITIES_TRACEFILE_WRITER_MCAPTRACEFILEWRITER_H_
#define OSIUTILITIES_TRACEFILE_WRITER_MCAPTRACEFILEWRITER_H_

#include <google/protobuf/message.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <mcap/mcap.hpp>
#include <memory>
#include <optional>

#include "osi-utilities/tracefile/Writer.h"
#include "osi-utilities/tracefile/writer/MCAPTraceFileChannel.h"

namespace osi3 {
/**
 * @brief MCAP format implementation of the trace file writer
 *
 * Handles writing OSI messages to MCAP format files with support for
 * channels, schemas, and metadata.
 *
 * @note Thread Safety: Not thread-safe. External synchronization required for concurrent access.
 */
class MCAPTraceFileWriter final : public osi3::TraceFileWriter {
   public:
    /** @brief Destructor, closes the file if still open */
    ~MCAPTraceFileWriter() override;
    /**
     * @brief Opens a trace file for writing using default MCAP options
     * @param file_path Path to the file to be created/opened
     * @return true if successful, false otherwise
     */
    bool Open(const std::filesystem::path& file_path) override;

    /**
     * @brief Opens a file for writing with additional options
     *
     * This alternative opening method allows specifying additional options
     * like compression and chunk size.
     *
     * @param file_path Path to the file to be created/opened
     * @param options Options for the MCAP writer
     * @return true if successful, false otherwise
     */
    bool Open(const std::filesystem::path& file_path, const mcap::McapWriterOptions& options);

    /**
     * @brief Writes a protobuf message to the file (type-erased, virtual)
     *
     * If the topic has not been registered via AddChannel(), it is auto-registered
     * using the message's protobuf descriptor and labelled with the message's embedded
     * OSI ``InterfaceVersion``. Required file metadata is also auto-added on first
     * successful write if not previously set via AddFileMetadata().
     *
     * @param message The protobuf message to write
     * @param topic Topic/channel name for the message
     * @return true if successful, false otherwise
     */
    bool WriteMessage(const google::protobuf::Message& message, const std::string& topic = "") override;

    /**
     * @brief Writes a protobuf message to the file (compile-time typed)
     * @tparam T Type of the protobuf message
     * @param top_level_message The message to write
     * @param topic Optional topic name for the message
     * @return true if successful, false otherwise
     */
    template <typename T>
    bool WriteMessage(const T& top_level_message, const std::string& topic);

    /**
     * @brief Adds metadata for the trace file
     *
     * A ``net.asam.osi.trace`` record is validated against the OSI trace file specification
     * (mandatory ``version``, ``min_osi_version``, ``max_osi_version``, ``min_protobuf_version``,
     * ``max_protobuf_version`` format/ordering, plus ``zero_time``/``creation_time`` XSD
     * ``dateTimeStamp`` format when present) and buffered until Close(), where
     * ``min/max_osi_version`` are updated to span the registered OSI channels' versions.
     * All other records are written immediately.
     *
     * @param metadata MCAP metadata object
     * @return true if successful, false if validation fails or writing fails
     */
    bool AddFileMetadata(const mcap::Metadata& metadata);

    /**
     * @brief Adds metadata for the trace file
     *
     * This overload allows for specification of metadata entries by name and key-value pairs
     *
     * @param name Name of the metadata entry
     * @param metadata_entries Key-value pairs of metadata
     * @return true if successful, false otherwise
     */
    bool AddFileMetadata(const std::string& name, const std::unordered_map<std::string, std::string>& metadata_entries);

    /**
     * @brief Prepares the required (by OSI spec.) metadata for the MCAP trace file.
     *
     * This function initializes and populates an `mcap::Metadata` object with information
     * specific to the OSI (Open Simulation Interface) trace format and its versioning.
     * The metadata includes details about the OSI version, protobuf version.
     *
     * @return mcap::Metadata Object containing the necessary metadata for the MCAP trace file.
     */
    static mcap::Metadata PrepareRequiredFileMetadata();

    /**
     * @brief Adds a new channel to the MCAP file
     * @param topic Name of the channel/topic (must not be empty)
     * @param descriptor Protobuf descriptor for the message type (must not be null)
     * @param channel_metadata Additional metadata for the channel (passed by value; OSI metadata is added in-place)
     * @return Channel ID for the newly created channel
     * @throws std::invalid_argument if topic is empty, descriptor is null, or mandatory OSI channel metadata fields are malformed
     * @throws std::runtime_error if topic already exists with a different message type or as a custom channel
     */
    uint16_t AddChannel(const std::string& topic, const google::protobuf::Descriptor* descriptor, std::unordered_map<std::string, std::string> channel_metadata = {});

    /**
     * @brief Helper function that returns the current time as a formatted string
     * @return Current timestamp as string in required format
     *
     * This helper function is intended to be used when creating metadata entries
     * that require timestamps, particularly for the OSI-specification mandatory metadata.
     * The timestamp format follows the OSI specification for zero_time and creation_time metadata.
     */
    static std::string GetCurrentTimeAsString();

    /**
     * @brief Closes the trace file and finalizes MCAP output
     */
    void Close() override;

    /**
     * @brief Gets the underlying MCAP writer instance
     * @return Pointer to the internal McapWriter object
     *
     * This function can be useful for advanced operations
     * like adding non-OSI message which requires direct access to
     * underlying the MCAP writer.
     */
    mcap::McapWriter* GetMcapWriter() { return mcap_writer_.get(); }

    /**
     * @brief Adds a custom (non-OSI) channel to the MCAP file
     *
     * Registers a channel with an arbitrary message encoding, optional schema, and
     * caller-provided metadata (for example ROS messages, JSON telemetry, or OSI
     * additional data channels) alongside OSI channels in the same MCAP file.
     *
     * When @p schema_name, @p schema_encoding, and @p schema_data are all empty, the
     * channel is registered without a schema (MCAP ``schema_id == 0``). Schemas with
     * identical ``(schema_name, schema_encoding, schema_data)`` are deduplicated.
     *
     * @param topic Unique name of the channel/topic (must not be empty)
     * @param message_encoding Message encoding (e.g. "json", "ros1", "protobuf", must not be empty)
     * @param schema_name Optional name for the schema (e.g. "sensor_msgs/PointCloud2")
     * @param schema_encoding Optional schema encoding (e.g. "ros1msg", "jsonschema")
     * @param schema_data Optional serialized schema definition
     * @param channel_metadata Optional metadata passed verbatim to the MCAP channel
     * @return Channel ID for the newly created channel
     * @throws std::invalid_argument if topic or message_encoding is empty, if schema_name is empty while schema_encoding or schema_data is provided, or if schema_encoding is empty
     * while schema_data is non-empty
     * @throws std::runtime_error if writer is not open or topic already exists
     */
    uint16_t AddCustomChannel(const std::string& topic, const std::string& message_encoding, const std::string& schema_name = "", const std::string& schema_encoding = "",
                              const std::string& schema_data = "", const std::unordered_map<std::string, std::string>& channel_metadata = {});

    /**
     * @brief Writes raw bytes to a registered custom (non-OSI) channel
     *
     * Does not auto-create ``net.asam.osi.trace`` file metadata on its own; per the OSI
     * trace specification that record applies only when OSI channels are present (or when
     * explicitly supplied via AddFileMetadata()).
     *
     * @param topic The custom channel topic (must have been registered via AddCustomChannel())
     * @param data Pointer to the serialized message bytes (may be nullptr only if data_size == 0)
     * @param data_size Size of the data in bytes
     * @param log_time Message log timestamp in nanoseconds
     * @param publish_time Optional publish timestamp in nanoseconds (defaults to log_time when std::nullopt)
     * @param sequence Optional message sequence number (defaults to 0)
     * @return true if successful, false otherwise
     */
    bool WriteCustomMessage(const std::string& topic, const std::byte* data, size_t data_size, mcap::Timestamp log_time, std::optional<mcap::Timestamp> publish_time = std::nullopt,
                            uint32_t sequence = 0);

   private:
    /** @brief Buffers the auto-generated net.asam.osi.trace metadata if none is pending yet */
    void EnsurePendingMetadata();
    /** @brief Writes the buffered net.asam.osi.trace record, filling min/max_osi_version from the channels */
    void FinalizeFileMetadata();

    std::ofstream trace_file_;                                                             /**< Trace file stream */
    std::unique_ptr<mcap::McapWriter> mcap_writer_ = std::make_unique<mcap::McapWriter>(); /**< MCAP writer instance (recreated on Close() so prior schemas/channels do not leak) */
    mcap::McapWriterOptions mcap_options_{"protobuf"};                                     /**< MCAP writer configuration */
    MCAPTraceFileChannel channel_{*mcap_writer_};                                          /**< Delegated channel/schema management */
    bool required_metadata_added_ = false;                                                 /**< Flag to track if required metadata has been added */
    /** @brief Buffered net.asam.osi.trace record, written at Close() once OSI versions are known */
    std::optional<mcap::Metadata> pending_osi_metadata_;
};

/** @brief Alias for MCAPTraceFileWriter matching Python naming convention */
using MultiTraceFileWriter = MCAPTraceFileWriter;

}  // namespace osi3
#endif  // OSIUTILITIES_TRACEFILE_WRITER_MCAPTRACEFILEWRITER_H_
