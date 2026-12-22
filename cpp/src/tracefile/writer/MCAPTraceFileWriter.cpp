//
// Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)
// SPDX-License-Identifier: MPL-2.0
//

#include "osi-utilities/tracefile/writer/MCAPTraceFileWriter.h"

#include <stdexcept>
#include <utility>

#include "MCAPWriterUtils.h"
#include "osi_groundtruth.pb.h"
#include "osi_hostvehicledata.pb.h"
#include "osi_motionrequest.pb.h"
#include "osi_sensordata.pb.h"
#include "osi_sensorview.pb.h"
#include "osi_streamingupdate.pb.h"
#include "osi_trafficcommand.pb.h"
#include "osi_trafficcommandupdate.pb.h"
#include "osi_trafficupdate.pb.h"

namespace osi3 {

MCAPTraceFileWriter::~MCAPTraceFileWriter() {
    if (trace_file_.is_open()) {
        Close();
    }
}

auto MCAPTraceFileWriter::Open(const std::filesystem::path& file_path) -> bool {
    // prevent opening again if already opened
    if (trace_file_.is_open()) {
        std::cerr << "ERROR: Opening file " << file_path << ", writer has already a file opened" << std::endl;
        return false;
    }

    trace_file_.open(file_path, std::ios::binary);
    if (!trace_file_) {
        std::cerr << "ERROR: Opening file " << file_path << std::endl;
        return false;
    }
    mcap_writer_->open(trace_file_, mcap_options_);
    return true;
}

auto MCAPTraceFileWriter::Open(const std::filesystem::path& file_path, const mcap::McapWriterOptions& options) -> bool {
    mcap_options_ = options;
    return this->Open(file_path);
}

auto MCAPTraceFileWriter::WriteMessage(const google::protobuf::Message& message, const std::string& topic) -> bool {
    if (!(trace_file_ && trace_file_.is_open())) {
        std::cerr << "ERROR: cannot write message, file is not open\n";
        return false;
    }
    if (!channel_.WriteMessage(message, topic)) {
        return false;
    }
    // Buffer the net.asam.osi.trace record only after a message was actually written; it is
    // emitted at Close() with min/max_osi_version spanning the channels' OSI versions.
    EnsurePendingMetadata();
    return true;
}

template <typename T>
auto MCAPTraceFileWriter::WriteMessage(const T& top_level_message, const std::string& topic) -> bool {
    if (!(trace_file_ && trace_file_.is_open())) {
        std::cerr << "ERROR: cannot write message, file is not open\n";
        return false;
    }
    if (!channel_.WriteMessage(top_level_message, topic)) {
        return false;
    }
    // Buffer the net.asam.osi.trace record only after a message was actually written; it is
    // emitted at Close() with min/max_osi_version spanning the channels' OSI versions.
    EnsurePendingMetadata();
    return true;
}

auto MCAPTraceFileWriter::AddFileMetadata(const mcap::Metadata& metadata) -> bool {
    // The net.asam.osi.trace record is buffered and written at Close(), so that
    // min/max_osi_version can be filled from the OSI versions of all channels.
    if (metadata.name == "net.asam.osi.trace") {
        if (required_metadata_added_) {
            std::cerr << "ERROR: cannot add net.asam.osi.trace metadata record, it was already added.\n";
            return false;
        }

        constexpr std::array<const char*, 5> kRequiredFields = {"version", "min_osi_version", "max_osi_version", "min_protobuf_version", "max_protobuf_version"};
        for (const auto& field : kRequiredFields) {
            if (metadata.metadata.find(field) == metadata.metadata.end()) {
                std::cerr << "ERROR: cannot add net.asam.osi.trace metadata record without a " << field << " field.\n";
                return false;
            }
        }
        pending_osi_metadata_ = metadata;
        // "version" is the OSI trace-file format version and must be major.minor.patch; normalize
        // any caller-supplied pre-release/build suffix (e.g. "3.8.0-rc1" -> "3.8.0") for conformance.
        pending_osi_metadata_->metadata["version"] = mcap_utils::NormalizeOsiVersionString(pending_osi_metadata_->metadata["version"]);
        required_metadata_added_ = true;
        return true;
    }

    // All other metadata records are written immediately.
    if (const auto status = mcap_writer_->write(metadata); status.code != mcap::StatusCode::Success) {
        std::cerr << "ERROR: Failed to write metadata with name " << metadata.name << "\n" << status.message;
        return false;
    }
    return true;
}

auto MCAPTraceFileWriter::AddFileMetadata(const std::string& name, const std::unordered_map<std::string, std::string>& metadata_entries) -> bool {
    mcap::Metadata metadata;
    metadata.name = name;
    metadata.metadata = metadata_entries;
    return this->AddFileMetadata(metadata);
}

void MCAPTraceFileWriter::Close() {
    FinalizeFileMetadata();
    mcap_writer_->close();
    trace_file_.close();
    // Upstream McapWriter::close() retains schemas_, channels_, and schemaCount/channelCount
    // across reopen; replace the instance so a reopened writer starts from a clean slate.
    auto fresh_writer = std::make_unique<mcap::McapWriter>();
    channel_.Reset(*fresh_writer);
    mcap_writer_ = std::move(fresh_writer);
}

void MCAPTraceFileWriter::EnsurePendingMetadata() {
    if (!pending_osi_metadata_.has_value()) {
        pending_osi_metadata_ = PrepareRequiredFileMetadata();
        required_metadata_added_ = true;
    }
}

void MCAPTraceFileWriter::FinalizeFileMetadata() {
    if (!pending_osi_metadata_.has_value()) {
        return;  // nothing written and no metadata added: no record to finalize
    }
    auto& metadata = *pending_osi_metadata_;

    // The file range must cover every channel's osi_version label, so derive it from the channels.
    // Without channels, keep caller-provided values and fall back to the linked OSI library version.
    channel_.FillOsiVersionRange(metadata);
    for (const char* field : {"min_osi_version", "max_osi_version"}) {
        if (auto& value = metadata.metadata[field]; value.empty()) {
            value = mcap_utils::GetOsiVersionString();
        }
    }

    if (const auto status = mcap_writer_->write(metadata); status.code != mcap::StatusCode::Success) {
        std::cerr << "ERROR: Failed to write net.asam.osi.trace metadata\n" << status.message;
    }
    pending_osi_metadata_.reset();
    required_metadata_added_ = false;
}

auto MCAPTraceFileWriter::PrepareRequiredFileMetadata() -> mcap::Metadata { return MCAPTraceFileChannel::PrepareRequiredFileMetadata(); }

auto MCAPTraceFileWriter::AddChannel(const std::string& topic, const google::protobuf::Descriptor* descriptor,
                                     std::unordered_map<std::string, std::string> channel_metadata) -> uint16_t {
    return channel_.AddChannel(topic, descriptor, std::move(channel_metadata));
}

auto MCAPTraceFileWriter::AddCustomChannel(const std::string& topic, const std::string& message_encoding, const std::string& schema_name, const std::string& schema_encoding,
                                           const std::string& schema_data, const std::unordered_map<std::string, std::string>& channel_metadata) -> uint16_t {
    if (!(trace_file_ && trace_file_.is_open())) {
        throw std::runtime_error("Writer is not open");
    }
    return channel_.AddCustomChannel(topic, message_encoding, schema_name, schema_encoding, schema_data, channel_metadata);
}

auto MCAPTraceFileWriter::WriteCustomMessage(const std::string& topic, const std::byte* data, size_t data_size, mcap::Timestamp log_time,
                                             std::optional<mcap::Timestamp> publish_time, uint32_t sequence) -> bool {
    if (!(trace_file_ && trace_file_.is_open())) {
        std::cerr << "ERROR: cannot write custom message, file is not open\n";
        return false;
    }
    return channel_.WriteCustomMessage(topic, data, data_size, log_time, publish_time, sequence);
}

auto MCAPTraceFileWriter::GetCurrentTimeAsString() -> std::string { return MCAPTraceFileChannel::GetCurrentTimeAsString(); }

// template instantiations of allowed OSI top-level messages
template bool MCAPTraceFileWriter::WriteMessage<osi3::GroundTruth>(const osi3::GroundTruth&, const std::string&);
template bool MCAPTraceFileWriter::WriteMessage<osi3::SensorData>(const osi3::SensorData&, const std::string&);
template bool MCAPTraceFileWriter::WriteMessage<osi3::SensorView>(const osi3::SensorView&, const std::string&);
template bool MCAPTraceFileWriter::WriteMessage<osi3::HostVehicleData>(const osi3::HostVehicleData&, const std::string&);
template bool MCAPTraceFileWriter::WriteMessage<osi3::TrafficCommand>(const osi3::TrafficCommand&, const std::string&);
template bool MCAPTraceFileWriter::WriteMessage<osi3::TrafficCommandUpdate>(const osi3::TrafficCommandUpdate&, const std::string&);
template bool MCAPTraceFileWriter::WriteMessage<osi3::TrafficUpdate>(const osi3::TrafficUpdate&, const std::string&);
template bool MCAPTraceFileWriter::WriteMessage<osi3::MotionRequest>(const osi3::MotionRequest&, const std::string&);
template bool MCAPTraceFileWriter::WriteMessage<osi3::StreamingUpdate>(const osi3::StreamingUpdate&, const std::string&);
}  // namespace osi3
