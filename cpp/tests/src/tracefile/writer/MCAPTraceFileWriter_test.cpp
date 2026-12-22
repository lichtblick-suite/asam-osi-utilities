//
// Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)
// SPDX-License-Identifier: MPL-2.0
//

#include "osi-utilities/tracefile/writer/MCAPTraceFileWriter.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <mcap/reader.hpp>
#include <regex>
#include <string>
#include <type_traits>
#include <unordered_map>

#include "../../../../src/tracefile/writer/MCAPWriterUtils.h"
#include "../../TestUtilities.h"
#include "osi-utilities/tracefile/reader/MCAPTraceFileReader.h"
#include "osi_groundtruth.pb.h"
#include "osi_sensordata.pb.h"

class MCAPTraceFileWriterTest : public ::testing::Test {
   protected:
    osi3::MCAPTraceFileWriter writer_;
    std::filesystem::path test_file_;

    void SetUp() override { test_file_ = osi3::testing::MakeTempPath("mcap", osi3::testing::FileExtensions::kMcap); }

    void TearDown() override {
        writer_.Close();
        osi3::testing::SafeRemoveTestFile(test_file_);
    }

    void AddRequiredMetadata() {
        auto required_metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
        required_metadata.metadata["description"] = "Example mcap trace file created with the ASAM OSI utilities library.";  // optional description
        if (!writer_.AddFileMetadata(required_metadata)) {
            throw std::runtime_error("Failed to add required metadata.");
        }
    }
};

TEST_F(MCAPTraceFileWriterTest, OpenCloseFile) {
    EXPECT_TRUE(writer_.Open(test_file_));
    EXPECT_TRUE(std::filesystem::exists(test_file_));
    writer_.Close();
}

TEST_F(MCAPTraceFileWriterTest, OpenWithCustomOptions) {
    mcap::McapWriterOptions mcap_options{"protobuf"};
    mcap_options.compression = mcap::Compression::None;
    mcap_options.chunkSize = 1024;

    EXPECT_TRUE(writer_.Open(test_file_, mcap_options));
    AddRequiredMetadata();

    // Write a test message to verify the options were applied
    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(123);
    ground_truth.mutable_timestamp()->set_nanos(456);

    // Add channel for ground truth
    const std::string topic = "/ground_truth";
    writer_.AddChannel(topic, osi3::GroundTruth::descriptor(), {});

    EXPECT_TRUE(writer_.WriteMessage(ground_truth, topic));

    writer_.Close();

    // Verify file exists and has non-zero size
    EXPECT_TRUE(std::filesystem::exists(test_file_));
    EXPECT_GT(std::filesystem::file_size(test_file_), 0);
}

TEST_F(MCAPTraceFileWriterTest, WriteMessage) {
    ASSERT_TRUE(writer_.Open(test_file_));
    AddRequiredMetadata();
    // Create test message
    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(123);
    ground_truth.mutable_timestamp()->set_nanos(456);

    // Add channel for ground truth
    const std::string topic = "/ground_truth";
    writer_.AddChannel(topic, osi3::GroundTruth::descriptor(), {});

    // Write message
    EXPECT_TRUE(writer_.WriteMessage(ground_truth, topic));
}

TEST_F(MCAPTraceFileWriterTest, WriteWithoutExplicitMetadataSucceeds) {
    ASSERT_TRUE(writer_.Open(test_file_));
    // Create test message
    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(123);
    ground_truth.mutable_timestamp()->set_nanos(456);

    // Add channel for ground truth
    const std::string topic = "/ground_truth";
    writer_.AddChannel(topic, osi3::GroundTruth::descriptor(), {});

    // Writing without explicitly adding metadata now succeeds: the required
    // net.asam.osi.trace record is auto-generated and finalized at Close().
    EXPECT_TRUE(writer_.WriteMessage(ground_truth, topic));
    writer_.Close();
    EXPECT_GT(std::filesystem::file_size(test_file_), 0);
}

TEST_F(MCAPTraceFileWriterTest, SetMetadata) {
    ASSERT_TRUE(writer_.Open(test_file_));

    const std::unordered_map<std::string, std::string> metadata{{"key1", "value1"}, {"key2", "value2"}};

    EXPECT_TRUE(writer_.AddFileMetadata("test_metadata", metadata));
}

TEST_F(MCAPTraceFileWriterTest, AddChannel) {
    ASSERT_TRUE(writer_.Open(test_file_));

    const std::string topic = "/ground_truth";
    const std::unordered_map<std::string, std::string> channel_metadata{{"description", "Test channel"}};

    const uint16_t channel_id = writer_.AddChannel(topic, osi3::GroundTruth::descriptor(), channel_metadata);
    EXPECT_GT(channel_id, 0);

    // Test adding same topic with same schema
    const uint16_t second_id = writer_.AddChannel(topic, osi3::GroundTruth::descriptor(), channel_metadata);
    EXPECT_EQ(channel_id, second_id);
}

TEST_F(MCAPTraceFileWriterTest, WriteMessageWithoutChannel) {
    ASSERT_TRUE(writer_.Open(test_file_));

    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(123);

    // Try writing without adding channel first
    EXPECT_FALSE(writer_.WriteMessage(ground_truth, "/ground_truth"));
}

TEST_F(MCAPTraceFileWriterTest, WriteMessageWithEmptyTopic) {
    ASSERT_TRUE(writer_.Open(test_file_));

    const osi3::GroundTruth ground_truth;
    EXPECT_FALSE(writer_.WriteMessage(ground_truth, ""));
}

TEST_F(MCAPTraceFileWriterTest, GetCurrentTimeAsString) {
    const std::string timestamp = osi3::MCAPTraceFileWriter::GetCurrentTimeAsString();
    const std::regex iso8601_pattern(
        "-?([1-9][0-9]{3,}|0[0-9]{3})-(0[1-9]|1[0-2])-(0[1-9]|[12][0-9]|3[01])"
        "T(([01][0-9]|2[0-3]):[0-5][0-9]:[0-5][0-9](\\.[0-9]+)?|(24:00:00(\\.0+)?))"
        "(Z|(\\+|-)((0[0-9]|1[0-3]):[0-5][0-9]|14:00))");
    EXPECT_TRUE(std::regex_match(timestamp, iso8601_pattern));
}

TEST_F(MCAPTraceFileWriterTest, PrepareRequiredFileMetadata) {
    const auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
    EXPECT_EQ(metadata.name, "net.asam.osi.trace");
    ASSERT_NE(metadata.metadata.find("version"), metadata.metadata.end());
    // version is the normalized OSI trace-file FORMAT version (major.minor.patch)
    EXPECT_EQ(metadata.metadata.at("version"), osi3::mcap_utils::NormalizeOsiVersionString(OSI_TRACE_FILE_SPEC_VERSION));
    EXPECT_TRUE(std::regex_match(metadata.metadata.at("version"), std::regex(R"(\d+\.\d+\.\d+)")));
    // min/max_osi_version default to the linked OSI library version, so the record is valid standalone
    const auto library_version = osi3::mcap_utils::GetOsiVersionString();
    EXPECT_EQ(metadata.metadata.at("min_osi_version"), library_version);
    EXPECT_EQ(metadata.metadata.at("max_osi_version"), library_version);
    EXPECT_NE(metadata.metadata.find("min_protobuf_version"), metadata.metadata.end());
    EXPECT_NE(metadata.metadata.find("max_protobuf_version"), metadata.metadata.end());
}

TEST_F(MCAPTraceFileWriterTest, AddFileMetadataDuplicate) {
    ASSERT_TRUE(writer_.Open(test_file_));
    auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
    EXPECT_TRUE(writer_.AddFileMetadata(metadata));
    // Try adding the same required metadata again
    EXPECT_FALSE(writer_.AddFileMetadata(metadata));
}

TEST_F(MCAPTraceFileWriterTest, OpenFileAlreadyOpened) {
    ASSERT_TRUE(writer_.Open(test_file_));
    // Try opening again while already open
    EXPECT_FALSE(writer_.Open(test_file_));
}

TEST_F(MCAPTraceFileWriterTest, OpenInvalidPath) {
    // Try opening a file in a non-existent directory
    EXPECT_FALSE(writer_.Open("/nonexistent/directory/test.mcap"));
}

TEST_F(MCAPTraceFileWriterTest, WriteMessageToClosedFile) {
    ASSERT_TRUE(writer_.Open(test_file_));
    writer_.Close();

    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(123);
    const std::string topic = "/ground_truth";

    EXPECT_FALSE(writer_.WriteMessage(ground_truth, topic));
}

TEST_F(MCAPTraceFileWriterTest, AddFileMetadataMissingRequiredFields) {
    ASSERT_TRUE(writer_.Open(test_file_));
    mcap::Metadata metadata;
    metadata.name = "net.asam.osi.trace";
    metadata.metadata["version"] = "1.0.0";  // Missing other required fields
    EXPECT_FALSE(writer_.AddFileMetadata(metadata));
}

TEST_F(MCAPTraceFileWriterTest, WriteMessageTopicNotFound) {
    ASSERT_TRUE(writer_.Open(test_file_));
    AddRequiredMetadata();

    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(123);

    // Try to write to a non-existent topic
    const std::string nonexistent_topic = "/nonexistent_topic";
    EXPECT_FALSE(writer_.WriteMessage(ground_truth, nonexistent_topic));
}

TEST_F(MCAPTraceFileWriterTest, WriteMessageFailedWrite) {
    ASSERT_TRUE(writer_.Open(test_file_));
    AddRequiredMetadata();

    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(123);

    const std::string topic = "/ground_truth";
    writer_.AddChannel(topic, osi3::GroundTruth::descriptor(), {});

    // Terminate file to force write failure
    writer_.GetMcapWriter()->terminate();

    EXPECT_FALSE(writer_.WriteMessage(ground_truth, topic));
}

TEST_F(MCAPTraceFileWriterTest, AddNonOsiMetadataFailedWrite) {
    ASSERT_TRUE(writer_.Open(test_file_));
    // Terminate the writer so the immediate write of a non-OSI metadata record fails.
    // (The net.asam.osi.trace record is buffered and only written at Close().)
    writer_.GetMcapWriter()->terminate();
    const std::unordered_map<std::string, std::string> entries{{"key", "value"}};
    EXPECT_FALSE(writer_.AddFileMetadata("custom.metadata", entries));
}

TEST_F(MCAPTraceFileWriterTest, AddChannelTopicExistsWithDifferentType) {
    ASSERT_TRUE(writer_.Open(test_file_));

    const std::string topic = "/test_topic";
    writer_.AddChannel(topic, osi3::GroundTruth::descriptor(), {});

    // Try to add same topic with different message type
    EXPECT_THROW(writer_.AddChannel(topic, osi3::SensorData::descriptor(), {}), std::runtime_error);
}

TEST_F(MCAPTraceFileWriterTest, AddChannelReuseExistingSchema) {
    ASSERT_TRUE(writer_.Open(test_file_));

    const std::string topic1 = "/topic1";
    const std::string topic2 = "/topic2";
    const uint16_t channel_id1 = writer_.AddChannel(topic1, osi3::GroundTruth::descriptor(), {});
    const uint16_t channel_id2 = writer_.AddChannel(topic2, osi3::GroundTruth::descriptor(), {});

    EXPECT_GT(channel_id1, 0);
    EXPECT_GT(channel_id2, 0);
    EXPECT_NE(channel_id1, channel_id2);
}

TEST_F(MCAPTraceFileWriterTest, WriteMultipleMessageTypes) {
    ASSERT_TRUE(writer_.Open(test_file_));
    AddRequiredMetadata();

    writer_.AddChannel("gt_topic", osi3::GroundTruth::descriptor());
    writer_.AddChannel("sd_topic", osi3::SensorData::descriptor());

    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    EXPECT_TRUE(writer_.WriteMessage(gt, "gt_topic"));

    osi3::SensorData sd;
    sd.mutable_timestamp()->set_seconds(2);
    EXPECT_TRUE(writer_.WriteMessage(sd, "sd_topic"));

    writer_.Close();
    EXPECT_TRUE(std::filesystem::exists(test_file_));
    EXPECT_GT(std::filesystem::file_size(test_file_), 0);
}

TEST_F(MCAPTraceFileWriterTest, AddChannelAutoOsiVersion) {
    ASSERT_TRUE(writer_.Open(test_file_));

    const std::string topic = "/test_channel";
    writer_.AddChannel(topic, osi3::GroundTruth::descriptor());

    AddRequiredMetadata();
    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    writer_.WriteMessage(gt, topic);
    writer_.Close();

    // Verify channel metadata by reading the MCAP file directly
    std::ifstream file(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(file).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());

    bool found_osi_version = false;
    for (const auto& [channel_id, channel] : mcap_reader.channels()) {
        if (channel->topic == topic) {
            if (channel->metadata.count("net.asam.osi.trace.channel.osi_version") != 0) {
                found_osi_version = true;
                EXPECT_FALSE(channel->metadata.at("net.asam.osi.trace.channel.osi_version").empty());
            }
        }
    }
    EXPECT_TRUE(found_osi_version);
    mcap_reader.close();
}

TEST_F(MCAPTraceFileWriterTest, AddChannelAutoProtobufVersion) {
    ASSERT_TRUE(writer_.Open(test_file_));

    const std::string topic = "/test_channel";
    writer_.AddChannel(topic, osi3::GroundTruth::descriptor());

    AddRequiredMetadata();
    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    writer_.WriteMessage(gt, topic);
    writer_.Close();

    // Verify channel metadata
    std::ifstream file(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(file).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());

    bool found_protobuf_version = false;
    for (const auto& [channel_id, channel] : mcap_reader.channels()) {
        if (channel->topic == topic) {
            if (channel->metadata.count("net.asam.osi.trace.channel.protobuf_version") != 0) {
                found_protobuf_version = true;
                EXPECT_FALSE(channel->metadata.at("net.asam.osi.trace.channel.protobuf_version").empty());
            }
        }
    }
    EXPECT_TRUE(found_protobuf_version);
    mcap_reader.close();
}

// ============================================================================
// net.asam.osi.trace metadata versioning (version / min_osi_version / max_osi_version)
// ============================================================================

namespace {

// Reads back the net.asam.osi.trace metadata map from a written file via the project reader.
auto ReadOsiTraceMetadata(const std::filesystem::path& path) -> std::unordered_map<std::string, std::string> {
    osi3::MCAPTraceFileReader reader;
    EXPECT_TRUE(reader.Open(path));
    for (const auto& [name, kv_map] : reader.GetFileMetadata()) {
        if (name == "net.asam.osi.trace") {
            return kv_map;
        }
    }
    return {};
}

void SetOsiVersion(osi3::GroundTruth& message, uint32_t major, uint32_t minor, uint32_t patch) {
    message.mutable_version()->set_version_major(major);
    message.mutable_version()->set_version_minor(minor);
    message.mutable_version()->set_version_patch(patch);
}

}  // namespace

TEST_F(MCAPTraceFileWriterTest, MetadataVersionIsNormalizedFormatVersion) {
    ASSERT_TRUE(writer_.Open(test_file_));
    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(1);
    SetOsiVersion(ground_truth, 3, 5, 2);
    writer_.AddChannel("gt", osi3::GroundTruth::descriptor());
    ASSERT_TRUE(writer_.WriteMessage(ground_truth, "gt"));
    writer_.Close();

    const auto metadata = ReadOsiTraceMetadata(test_file_);
    ASSERT_FALSE(metadata.empty());
    // "version" is the trace-file FORMAT version, independent of the data's OSI version.
    EXPECT_EQ(metadata.at("version"), osi3::mcap_utils::NormalizeOsiVersionString(OSI_TRACE_FILE_SPEC_VERSION));
    EXPECT_TRUE(std::regex_match(metadata.at("version"), std::regex(R"(\d+\.\d+\.\d+)")));
}

TEST_F(MCAPTraceFileWriterTest, MinMaxOsiVersionSpansChannelLabels) {
    ASSERT_TRUE(writer_.Open(test_file_));
    writer_.AddChannel("gt_old", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "3.5.2"}});
    writer_.AddChannel("gt_new", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "3.7.0"}});

    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(1);
    ASSERT_TRUE(writer_.WriteMessage(ground_truth, "gt_old"));
    ASSERT_TRUE(writer_.WriteMessage(ground_truth, "gt_new"));
    writer_.Close();

    const auto metadata = ReadOsiTraceMetadata(test_file_);
    ASSERT_FALSE(metadata.empty());
    EXPECT_EQ(metadata.at("min_osi_version"), "3.5.2");
    EXPECT_EQ(metadata.at("max_osi_version"), "3.7.0");
}

TEST_F(MCAPTraceFileWriterTest, AutoRegisteredChannelLabelledFromMessageVersion) {
    ASSERT_TRUE(writer_.Open(test_file_));
    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(1);
    SetOsiVersion(ground_truth, 3, 6, 1);
    ASSERT_TRUE(writer_.WriteMessage(static_cast<const google::protobuf::Message&>(ground_truth), "gt"));
    writer_.Close();

    const auto metadata = ReadOsiTraceMetadata(test_file_);
    ASSERT_FALSE(metadata.empty());
    EXPECT_EQ(metadata.at("min_osi_version"), "3.6.1");
    EXPECT_EQ(metadata.at("max_osi_version"), "3.6.1");

    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(test_file_.string()).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());
    ASSERT_EQ(mcap_reader.channels().size(), 1U);
    EXPECT_EQ(mcap_reader.channels().begin()->second->metadata.at("net.asam.osi.trace.channel.osi_version"), "3.6.1");
    mcap_reader.close();
}

TEST_F(MCAPTraceFileWriterTest, MinMaxOsiVersionFallsBackToLibraryVersion) {
    ASSERT_TRUE(writer_.Open(test_file_));
    writer_.AddChannel("gt", osi3::GroundTruth::descriptor());
    osi3::GroundTruth no_version;
    no_version.mutable_timestamp()->set_seconds(1);
    ASSERT_TRUE(writer_.WriteMessage(no_version, "gt"));
    writer_.Close();

    const auto metadata = ReadOsiTraceMetadata(test_file_);
    ASSERT_FALSE(metadata.empty());
    const auto library_version = osi3::mcap_utils::GetOsiVersionString();
    EXPECT_EQ(metadata.at("min_osi_version"), library_version);
    EXPECT_EQ(metadata.at("max_osi_version"), library_version);
}

TEST_F(MCAPTraceFileWriterTest, ChannelLabelsOverrideUserSuppliedMinMaxOsiVersion) {
    ASSERT_TRUE(writer_.Open(test_file_));
    auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
    metadata.metadata["min_osi_version"] = "3.0.0";
    metadata.metadata["max_osi_version"] = "3.0.0";
    ASSERT_TRUE(writer_.AddFileMetadata(metadata));

    // The file range must cover the channel's osi_version, so it wins over the caller's range.
    writer_.AddChannel("gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "3.6.1"}});
    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(1);
    ASSERT_TRUE(writer_.WriteMessage(ground_truth, "gt"));
    writer_.Close();

    const auto written = ReadOsiTraceMetadata(test_file_);
    ASSERT_FALSE(written.empty());
    EXPECT_EQ(written.at("min_osi_version"), "3.6.1");
    EXPECT_EQ(written.at("max_osi_version"), "3.6.1");
}

TEST_F(MCAPTraceFileWriterTest, MessageVersionMismatchWarnsOncePerChannel) {
    ASSERT_TRUE(writer_.Open(test_file_));
    writer_.AddChannel("gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "3.5.0"}});
    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(1);
    SetOsiVersion(ground_truth, 3, 6, 0);

    testing::internal::CaptureStderr();
    EXPECT_TRUE(writer_.WriteMessage(ground_truth, "gt"));
    EXPECT_TRUE(writer_.WriteMessage(ground_truth, "gt"));
    const auto output = testing::internal::GetCapturedStderr();
    writer_.Close();

    const auto first = output.find("OSI version 3.6.0");
    ASSERT_NE(first, std::string::npos) << output;
    EXPECT_EQ(output.find("OSI version 3.6.0", first + 1), std::string::npos) << output;
}

TEST_F(MCAPTraceFileWriterTest, ReopenedWriterForgetsPreviousChannels) {
    ASSERT_TRUE(writer_.Open(test_file_));
    writer_.AddChannel("gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "3.5.0"}});
    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(1);
    ASSERT_TRUE(writer_.WriteMessage(ground_truth, "gt"));
    writer_.Close();

    const auto second_file = test_file_.parent_path() / ("second_" + test_file_.filename().string());
    ASSERT_TRUE(writer_.Open(second_file));
    writer_.AddChannel("gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "3.7.0"}});
    ASSERT_TRUE(writer_.WriteMessage(ground_truth, "gt"));
    writer_.Close();

    const auto metadata = ReadOsiTraceMetadata(second_file);
    std::filesystem::remove(second_file);
    ASSERT_FALSE(metadata.empty());
    EXPECT_EQ(metadata.at("min_osi_version"), "3.7.0");
    EXPECT_EQ(metadata.at("max_osi_version"), "3.7.0");
}

TEST_F(MCAPTraceFileWriterTest, NormalizeOsiVersionStripsPreReleaseSuffix) {
    using osi3::mcap_utils::NormalizeOsiVersionString;
    EXPECT_EQ(NormalizeOsiVersionString("3.8.0"), "3.8.0");
    EXPECT_EQ(NormalizeOsiVersionString("3.8.0-rc1"), "3.8.0");
    EXPECT_EQ(NormalizeOsiVersionString("3.9.0-alpha.2+build.7"), "3.9.0");
    EXPECT_EQ(NormalizeOsiVersionString("10.20.30"), "10.20.30");
    EXPECT_EQ(NormalizeOsiVersionString("not-a-version"), "not-a-version");
    EXPECT_EQ(NormalizeOsiVersionString("99999999999999999999.0.0"), "99999999999999999999.0.0");
}

TEST_F(MCAPTraceFileWriterTest, ExplicitMetadataVersionIsNormalized) {
    ASSERT_TRUE(writer_.Open(test_file_));
    auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
    // A caller-supplied pre-release version must be normalized to major.minor.patch.
    metadata.metadata["version"] = "3.8.0-rc1";
    ASSERT_TRUE(writer_.AddFileMetadata(metadata));

    writer_.AddChannel("gt", osi3::GroundTruth::descriptor());
    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(1);
    SetOsiVersion(ground_truth, 3, 6, 1);
    ASSERT_TRUE(writer_.WriteMessage(ground_truth, "gt"));
    writer_.Close();

    const auto written = ReadOsiTraceMetadata(test_file_);
    ASSERT_FALSE(written.empty());
    EXPECT_EQ(written.at("version"), "3.8.0");
}

TEST_F(MCAPTraceFileWriterTest, FailedWriteDoesNotReserveOsiTraceMetadata) {
    ASSERT_TRUE(writer_.Open(test_file_));

    osi3::GroundTruth ground_truth;
    ground_truth.mutable_timestamp()->set_seconds(1);
    // Writing to an unregistered topic fails; this must not reserve the net.asam.osi.trace
    // record, so an explicit AddFileMetadata() afterwards still succeeds and is honored.
    EXPECT_FALSE(writer_.WriteMessage(ground_truth, "/unregistered"));

    auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
    metadata.metadata["min_osi_version"] = "3.1.0";
    metadata.metadata["max_osi_version"] = "3.1.0";
    EXPECT_TRUE(writer_.AddFileMetadata(metadata));
    writer_.Close();

    const auto written = ReadOsiTraceMetadata(test_file_);
    ASSERT_FALSE(written.empty());
    EXPECT_EQ(written.at("min_osi_version"), "3.1.0");
    EXPECT_EQ(written.at("max_osi_version"), "3.1.0");
}

TEST(MultiTraceFileWriterAliasTest, AliasResolvesToCorrectType) {
    static_assert(std::is_same_v<osi3::MultiTraceFileWriter, osi3::MCAPTraceFileWriter>, "MultiTraceFileWriter must alias MCAPTraceFileWriter");
}

TEST_F(MCAPTraceFileWriterTest, AddAndWriteCustomChannelBeforeOpenFails) {
    EXPECT_THROW(writer_.AddCustomChannel("custom/lidar", "ros1", "sensor_msgs/PointCloud2", "ros1msg", ""), std::runtime_error);
    const std::string payload = "data";
    EXPECT_FALSE(writer_.WriteCustomMessage("custom/lidar", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1));
}

TEST_F(MCAPTraceFileWriterTest, CustomChannelOnlyRoundtripOmitsOsiTraceMetadata) {
    ASSERT_TRUE(writer_.Open(test_file_));

    const auto json_id = writer_.AddCustomChannel("vehicle/status", "json", "vehicle.Status", "jsonschema", R"({"type":"object"})", {{"source", "can"}});
    const auto raw_id = writer_.AddCustomChannel("vehicle/raw", "application/octet-stream");
    EXPECT_GT(json_id, 0);
    EXPECT_GT(raw_id, 0);

    const std::string json_payload = R"({"speed":55})";
    const std::string raw_payload = "opaque_bytes";
    ASSERT_TRUE(writer_.WriteCustomMessage("vehicle/status", reinterpret_cast<const std::byte*>(json_payload.data()), json_payload.size(), 1'000'000'000, mcap::Timestamp{0}, 7));
    ASSERT_TRUE(writer_.WriteCustomMessage("vehicle/raw", reinterpret_cast<const std::byte*>(raw_payload.data()), raw_payload.size(), 2'000'000'000));
    writer_.Close();

    // Custom-only file without explicit AddFileMetadata must not fabricate net.asam.osi.trace
    EXPECT_TRUE(ReadOsiTraceMetadata(test_file_).empty());

    std::ifstream file(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(file).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());
    ASSERT_TRUE(mcap_reader.statistics().has_value());
    EXPECT_EQ(mcap_reader.statistics()->messageCount, 2U);
    EXPECT_EQ(mcap_reader.channels().size(), 2U);
    EXPECT_EQ(mcap_reader.schemas().size(), 1U);

    int count = 0;
    for (const auto& msg_view : mcap_reader.readMessages()) {
        ++count;
        const std::string body(reinterpret_cast<const char*>(msg_view.message.data), msg_view.message.dataSize);
        if (msg_view.channel->topic == "vehicle/status") {
            EXPECT_EQ(body, json_payload);
            EXPECT_EQ(msg_view.message.logTime, 1'000'000'000U);
            EXPECT_EQ(msg_view.message.publishTime, 0U);
            EXPECT_EQ(msg_view.message.sequence, 7U);
            EXPECT_EQ(msg_view.channel->metadata.at("source"), "can");
        } else {
            EXPECT_EQ(msg_view.channel->topic, "vehicle/raw");
            EXPECT_EQ(msg_view.schema, nullptr);
            EXPECT_EQ(body, raw_payload);
            EXPECT_EQ(msg_view.message.logTime, 2'000'000'000U);
            EXPECT_EQ(msg_view.message.publishTime, 2'000'000'000U);
            EXPECT_EQ(msg_view.message.sequence, 0U);
        }
    }
    EXPECT_EQ(count, 2);
    mcap_reader.close();
}

TEST_F(MCAPTraceFileWriterTest, MixedOSIAndCustomChannelsReadBackAndOsiVersionRange) {
    ASSERT_TRUE(writer_.Open(test_file_));

    writer_.AddChannel("osi/gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "3.6.1"}});
    writer_.AddCustomChannel("custom/json", "json", "vehicle.Status", "jsonschema", R"({"type":"object"})");
    writer_.AddCustomChannel("custom/schemaless", "application/octet-stream");

    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    ASSERT_TRUE(writer_.WriteMessage(gt, "osi/gt"));

    const std::string payload = R"({"speed":42})";
    ASSERT_TRUE(writer_.WriteCustomMessage("custom/json", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1'100'000'000));
    ASSERT_TRUE(writer_.WriteCustomMessage("custom/schemaless", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1'200'000'000));
    writer_.Close();

    const auto trace_meta = ReadOsiTraceMetadata(test_file_);
    ASSERT_FALSE(trace_meta.empty());
    EXPECT_EQ(trace_meta.at("min_osi_version"), "3.6.1");
    EXPECT_EQ(trace_meta.at("max_osi_version"), "3.6.1");

    // Skipping incompatible messages returns only the OSI message
    osi3::MCAPTraceFileReader skip_reader;
    skip_reader.SetSkipIncompatibleMessages(true);
    skip_reader.SetLogIncompatibleMessages(false);
    ASSERT_TRUE(skip_reader.Open(test_file_));
    const auto osi_msg = skip_reader.ReadMessage();
    ASSERT_TRUE(osi_msg.has_value());
    EXPECT_EQ(osi_msg->status, osi3::ReadStatus::kOk);
    EXPECT_EQ(osi_msg->channel_name, "osi/gt");
    EXPECT_FALSE(skip_reader.ReadMessage().has_value());
    skip_reader.Close();

    // Not skipping incompatible messages surfaces both custom channels as kIncompatible without throwing
    osi3::MCAPTraceFileReader all_reader;
    all_reader.SetSkipIncompatibleMessages(false);
    all_reader.SetLogIncompatibleMessages(false);
    ASSERT_TRUE(all_reader.Open(test_file_));
    int ok_count = 0;
    int incompatible_count = 0;
    while (const auto res = all_reader.ReadMessage()) {
        if (res->status == osi3::ReadStatus::kOk) {
            ++ok_count;
        } else if (res->status == osi3::ReadStatus::kIncompatible) {
            ++incompatible_count;
        }
    }
    EXPECT_EQ(ok_count, 1);
    EXPECT_EQ(incompatible_count, 2);
    all_reader.Close();
}

TEST_F(MCAPTraceFileWriterTest, CustomChannelCrossMethodGuardsAndReopenReset) {
    ASSERT_TRUE(writer_.Open(test_file_));
    writer_.AddChannel("osi/gt", osi3::GroundTruth::descriptor());
    writer_.AddCustomChannel("custom/data", "json");

    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    EXPECT_FALSE(writer_.WriteMessage(gt, "custom/data"));

    const std::string payload = "{}";
    EXPECT_FALSE(writer_.WriteCustomMessage("osi/gt", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1));
    EXPECT_FALSE(writer_.WriteCustomMessage("nonexistent", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1));
    writer_.Close();

    // Reopening the writer replaces the underlying McapWriter so prior OSI and custom
    // schemas/channels do not leak into the second file.
    const auto second_file = test_file_.parent_path() / ("second_custom_" + test_file_.filename().string());
    ASSERT_TRUE(writer_.Open(second_file));
    EXPECT_GT(writer_.AddCustomChannel("osi/gt", "json", "", "", "", {{"env", "file2"}}), 0);
    EXPECT_TRUE(writer_.WriteCustomMessage("osi/gt", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1));
    writer_.Close();

    std::ifstream in(second_file, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(in).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());
    EXPECT_TRUE(mcap_reader.schemas().empty());
    ASSERT_EQ(mcap_reader.channels().size(), 1U);
    EXPECT_EQ(mcap_reader.channels().begin()->second->topic, "osi/gt");
    EXPECT_EQ(mcap_reader.channels().begin()->second->messageEncoding, "json");
    EXPECT_EQ(mcap_reader.channels().begin()->second->metadata.at("env"), "file2");
    ASSERT_TRUE(mcap_reader.statistics().has_value());
    EXPECT_EQ(mcap_reader.statistics()->schemaCount, 0U);
    EXPECT_EQ(mcap_reader.statistics()->channelCount, 1U);
    mcap_reader.close();
    in.close();

    osi3::MCAPTraceFileReader osi_reader;
    ASSERT_TRUE(osi_reader.Open(second_file));
    EXPECT_EQ(osi_reader.GetAvailableTopics().size(), 1U);
    EXPECT_FALSE(osi_reader.GetMessageTypeForTopic("osi/gt").has_value());
    osi_reader.Close();
    osi3::testing::SafeRemoveTestFile(second_file);
}

TEST_F(MCAPTraceFileWriterTest, CustomChannelWithOsiSchemaNameNotMisclassifiedByReader) {
    ASSERT_TRUE(writer_.Open(test_file_));
    writer_.AddCustomChannel("gt/json", "json", "osi3.GroundTruth", "jsonschema", R"({"type":"object"})");
    writer_.AddCustomChannel("gt/pb_jsonschema", "protobuf", "osi3.GroundTruth", "jsonschema", R"({"type":"object"})");

    const std::string payload = R"({"timestamp":{"seconds":1}})";
    ASSERT_TRUE(writer_.WriteCustomMessage("gt/json", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1));
    ASSERT_TRUE(writer_.WriteCustomMessage("gt/pb_jsonschema", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 2));
    writer_.Close();

    osi3::MCAPTraceFileReader reader;
    reader.SetSkipIncompatibleMessages(false);
    reader.SetLogIncompatibleMessages(false);
    ASSERT_TRUE(reader.Open(test_file_));
    EXPECT_FALSE(reader.GetMessageTypeForTopic("gt/json").has_value());
    EXPECT_FALSE(reader.GetMessageTypeForTopic("gt/pb_jsonschema").has_value());

    int incompatible_count = 0;
    while (const auto res = reader.ReadMessage()) {
        EXPECT_EQ(res->status, osi3::ReadStatus::kIncompatible);
        ++incompatible_count;
    }
    EXPECT_EQ(incompatible_count, 2);
    reader.Close();
}

TEST_F(MCAPTraceFileWriterTest, AddFileMetadataRejectsMalformedVersionsAndRanges) {
    ASSERT_TRUE(writer_.Open(test_file_));

    for (const char* bad_version : {"", "not-a-version", "3.8", "3.8.0.1", "3.8.0foo", "v3.8.0", "03.8.0", " 3.8.0", "3.8.0-", "4294967296.0.0"}) {
        auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
        metadata.metadata["version"] = bad_version;
        EXPECT_FALSE(writer_.AddFileMetadata(metadata)) << "version=" << bad_version;
    }

    for (const char* field : {"min_osi_version", "max_osi_version", "min_protobuf_version", "max_protobuf_version"}) {
        for (const char* bad_version : {"", "bad", "3.8", "3.8.0-rc1", "03.8.0", "4294967296.0.0"}) {
            auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
            metadata.metadata[field] = bad_version;
            EXPECT_FALSE(writer_.AddFileMetadata(metadata)) << field << "=" << bad_version;
        }
    }

    // Inverted OSI range (including numeric 3.10.0 > 3.9.0)
    {
        auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
        metadata.metadata["min_osi_version"] = "3.10.0";
        metadata.metadata["max_osi_version"] = "3.9.0";
        EXPECT_FALSE(writer_.AddFileMetadata(metadata));
    }

    // Inverted protobuf range
    {
        auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
        metadata.metadata["min_protobuf_version"] = "6.0.0";
        metadata.metadata["max_protobuf_version"] = "5.29.3";
        EXPECT_FALSE(writer_.AddFileMetadata(metadata));
    }

    // Invalid zero_time and creation_time formats (missing timezone, date-only, empty, garbage)
    for (const char* time_field : {"zero_time", "creation_time"}) {
        for (const char* bad_time : {"", "not-a-timestamp", "2026-12-22", "2026-12-22T12:00:00", "2026-13-01T00:00:00Z"}) {
            auto metadata = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
            metadata.metadata[time_field] = bad_time;
            EXPECT_FALSE(writer_.AddFileMetadata(metadata)) << time_field << "=" << bad_time;
        }
    }

    // Rejected calls must not consume the slot; a subsequent valid record must succeed.
    auto valid = osi3::MCAPTraceFileWriter::PrepareRequiredFileMetadata();
    valid.metadata["version"] = "3.9.0-alpha.2+build.7";
    valid.metadata["zero_time"] = "2026-12-22T12:00:00.123+02:00";
    valid.metadata["creation_time"] = "2026-12-22T12:00:00Z";
    ASSERT_TRUE(writer_.AddFileMetadata(valid));
    writer_.Close();

    const auto written = ReadOsiTraceMetadata(test_file_);
    ASSERT_FALSE(written.empty());
    EXPECT_EQ(written.at("version"), "3.9.0");
    EXPECT_EQ(written.at("zero_time"), "2026-12-22T12:00:00.123+02:00");
    EXPECT_EQ(written.at("creation_time"), "2026-12-22T12:00:00Z");
}

TEST_F(MCAPTraceFileWriterTest, AddChannelRejectsMalformedMandatoryMetadataWithoutLeakingSchema) {
    ASSERT_TRUE(writer_.Open(test_file_));

    EXPECT_THROW(writer_.AddChannel("gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", ""}}), std::invalid_argument);
    EXPECT_THROW(writer_.AddChannel("gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "not-a-version"}}), std::invalid_argument);
    EXPECT_THROW(writer_.AddChannel("gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "3.8.0-rc1"}}), std::invalid_argument);
    EXPECT_THROW(writer_.AddChannel("gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.protobuf_version", "bad"}}), std::invalid_argument);
    writer_.Close();

    std::ifstream in(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(in).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());
    EXPECT_TRUE(mcap_reader.schemas().empty());
    EXPECT_TRUE(mcap_reader.channels().empty());
    mcap_reader.close();
    in.close();
}
