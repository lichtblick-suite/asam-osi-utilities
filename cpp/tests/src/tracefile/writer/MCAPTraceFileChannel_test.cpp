//
// Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)
// SPDX-License-Identifier: MPL-2.0
//

#include "osi-utilities/tracefile/writer/MCAPTraceFileChannel.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <mcap/reader.hpp>
#include <mcap/writer.hpp>
#include <string>
#include <vector>

#include "../../TestUtilities.h"
#include "osi-utilities/tracefile/reader/MCAPTraceFileReader.h"
#include "osi_groundtruth.pb.h"
#include "osi_sensorview.pb.h"

class MCAPTraceFileChannelTest : public ::testing::Test {
   protected:
    std::filesystem::path test_file_;
    std::ofstream file_stream_;
    mcap::McapWriter mcap_writer_;

    void SetUp() override { test_file_ = osi3::testing::MakeTempPath("channel_test", osi3::testing::FileExtensions::kMcap); }

    void TearDown() override {
        if (file_stream_.is_open()) {
            mcap_writer_.close();
            file_stream_.close();
        }
        osi3::testing::SafeRemoveTestFile(test_file_);
    }

    void OpenWriter() {
        file_stream_.open(test_file_, std::ios::binary);
        ASSERT_TRUE(file_stream_.is_open());
        mcap_writer_.open(file_stream_, mcap::McapWriterOptions("protobuf"));
    }

    void CloseWriter() {
        mcap_writer_.close();
        file_stream_.close();
    }
};

TEST_F(MCAPTraceFileChannelTest, WriteOSIMessagesWithExternalWriter) {
    OpenWriter();

    // Create channel helper attached to external writer
    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);

    // Add required OSI metadata
    const auto status = mcap_writer_.write(osi3::MCAPTraceFileChannel::PrepareRequiredFileMetadata());
    ASSERT_EQ(status.code, mcap::StatusCode::Success);

    // Add OSI channel
    const auto channel_id = osi_channel.AddChannel("ground_truth", osi3::GroundTruth::descriptor());
    EXPECT_GT(channel_id, 0);

    // Write OSI message
    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    gt.mutable_timestamp()->set_nanos(500000000);
    ASSERT_TRUE(osi_channel.WriteMessage(gt, "ground_truth"));

    CloseWriter();

    // Verify with reader
    osi3::MCAPTraceFileReader reader;
    ASSERT_TRUE(reader.Open(test_file_));

    const auto result = reader.ReadMessage();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->message_type, osi3::ReaderTopLevelMessage::kGroundTruth);
    EXPECT_EQ(result->channel_name, "ground_truth");

    reader.Close();
}

TEST_F(MCAPTraceFileChannelTest, MixedOSIAndNonOSIChannels) {
    OpenWriter();

    // Add a non-OSI channel first (user's own channel)
    mcap::Schema custom_schema("my.custom.Message", "protobuf", "");
    mcap_writer_.addSchema(custom_schema);
    mcap::Channel custom_channel("custom_topic", "protobuf", custom_schema.id);
    mcap_writer_.addChannel(custom_channel);

    // Now add OSI channels via helper
    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    ASSERT_EQ(mcap_writer_.write(osi3::MCAPTraceFileChannel::PrepareRequiredFileMetadata()).code, mcap::StatusCode::Success);
    osi_channel.AddChannel("osi/ground_truth", osi3::GroundTruth::descriptor());
    osi_channel.AddChannel("osi/sensor_view", osi3::SensorView::descriptor());

    // Write a custom message
    std::string custom_data = "custom payload";
    mcap::Message custom_msg;
    custom_msg.channelId = custom_channel.id;
    custom_msg.data = reinterpret_cast<const std::byte*>(custom_data.data());
    custom_msg.dataSize = custom_data.size();
    custom_msg.logTime = 1'000'000'000;
    custom_msg.publishTime = custom_msg.logTime;
    ASSERT_EQ(mcap_writer_.write(custom_msg).code, mcap::StatusCode::Success);

    // Write OSI messages
    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(2);
    ASSERT_TRUE(osi_channel.WriteMessage(gt, "osi/ground_truth"));

    osi3::SensorView sv;
    sv.mutable_timestamp()->set_seconds(3);
    ASSERT_TRUE(osi_channel.WriteMessage(sv, "osi/sensor_view"));

    CloseWriter();

    // Verify OSI messages can be read
    osi3::MCAPTraceFileReader reader;
    ASSERT_TRUE(reader.Open(test_file_));
    reader.SetSkipIncompatibleMessages(true);

    std::vector<std::string> osi_channels_read;
    while (reader.HasNext()) {
        const auto result = reader.ReadMessage();
        if (result.has_value()) {
            osi_channels_read.push_back(result->channel_name);
        }
    }

    ASSERT_EQ(osi_channels_read.size(), 2);
    EXPECT_EQ(osi_channels_read[0], "osi/ground_truth");
    EXPECT_EQ(osi_channels_read[1], "osi/sensor_view");

    reader.Close();
}

TEST_F(MCAPTraceFileChannelTest, SchemaDeduplication) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    ASSERT_EQ(mcap_writer_.write(osi3::MCAPTraceFileChannel::PrepareRequiredFileMetadata()).code, mcap::StatusCode::Success);

    // Add multiple channels with the same message type
    const auto id1 = osi_channel.AddChannel("gt_1", osi3::GroundTruth::descriptor());
    const auto id2 = osi_channel.AddChannel("gt_2", osi3::GroundTruth::descriptor());
    const auto id3 = osi_channel.AddChannel("gt_3", osi3::GroundTruth::descriptor());

    // Each channel should have a unique ID
    EXPECT_NE(id1, id2);
    EXPECT_NE(id2, id3);
    EXPECT_NE(id1, id3);

    // Write to all channels
    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    ASSERT_TRUE(osi_channel.WriteMessage(gt, "gt_1"));
    gt.mutable_timestamp()->set_seconds(2);
    ASSERT_TRUE(osi_channel.WriteMessage(gt, "gt_2"));
    gt.mutable_timestamp()->set_seconds(3);
    ASSERT_TRUE(osi_channel.WriteMessage(gt, "gt_3"));

    CloseWriter();

    // Verify file has only one schema but three channels
    std::ifstream file(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(file).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());

    // Count schemas with GroundTruth name
    int gt_schema_count = 0;
    for (const auto& [id, schema] : mcap_reader.schemas()) {
        if (schema->name == "osi3.GroundTruth") {
            ++gt_schema_count;
        }
    }
    EXPECT_EQ(gt_schema_count, 1);

    // Count channels
    EXPECT_EQ(mcap_reader.channels().size(), 3);

    mcap_reader.close();
}

TEST_F(MCAPTraceFileChannelTest, DuplicateTopicReturnsExistingId) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);

    const auto id1 = osi_channel.AddChannel("duplicate_topic", osi3::GroundTruth::descriptor());
    const auto id2 = osi_channel.AddChannel("duplicate_topic", osi3::GroundTruth::descriptor());

    // Same topic with same type should return the same channel ID
    EXPECT_EQ(id1, id2);

    CloseWriter();
}

TEST_F(MCAPTraceFileChannelTest, WriteToUnregisteredTopicFails) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);

    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);

    // Writing to a topic that was never added should fail
    EXPECT_FALSE(osi_channel.WriteMessage(gt, "nonexistent_topic"));

    CloseWriter();
}

TEST_F(MCAPTraceFileChannelTest, AddChannelTopicExistsWithDifferentType) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    osi_channel.AddChannel("topic", osi3::GroundTruth::descriptor());

    EXPECT_THROW(osi_channel.AddChannel("topic", osi3::SensorView::descriptor()), std::runtime_error);

    CloseWriter();
}

TEST_F(MCAPTraceFileChannelTest, WriteWithEmptyTopicFails) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    osi_channel.AddChannel("valid_topic", osi3::GroundTruth::descriptor());

    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);

    // Empty topic should fail
    EXPECT_FALSE(osi_channel.WriteMessage(gt, ""));

    CloseWriter();
}

TEST_F(MCAPTraceFileChannelTest, WriteMessageRejectsNegativeTimestamp) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    osi_channel.AddChannel("gt", osi3::GroundTruth::descriptor());

    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(-1);

    EXPECT_FALSE(osi_channel.WriteMessage(gt, "gt"));

    CloseWriter();
}

TEST_F(MCAPTraceFileChannelTest, PrepareRequiredFileMetadataContent) {
    const auto metadata = osi3::MCAPTraceFileChannel::PrepareRequiredFileMetadata();

    EXPECT_EQ(metadata.name, "net.asam.osi.trace");
    EXPECT_TRUE(metadata.metadata.find("version") != metadata.metadata.end());
    EXPECT_TRUE(metadata.metadata.find("min_osi_version") != metadata.metadata.end());
    EXPECT_TRUE(metadata.metadata.find("max_osi_version") != metadata.metadata.end());
    EXPECT_TRUE(metadata.metadata.find("min_protobuf_version") != metadata.metadata.end());
    EXPECT_TRUE(metadata.metadata.find("max_protobuf_version") != metadata.metadata.end());
}

TEST_F(MCAPTraceFileChannelTest, GetCurrentTimeAsStringFormat) {
    const auto time_str = osi3::MCAPTraceFileChannel::GetCurrentTimeAsString();

    // Should be in ISO 8601 format with Z suffix
    EXPECT_FALSE(time_str.empty());
    EXPECT_EQ(time_str.back(), 'Z');
    EXPECT_NE(time_str.find('T'), std::string::npos);
}

TEST_F(MCAPTraceFileChannelTest, ChannelMetadataContainsOSIVersion) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    osi_channel.AddChannel("gt", osi3::GroundTruth::descriptor());

    // Write at least one message so the channel is persisted in a chunk
    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    ASSERT_TRUE(osi_channel.WriteMessage(gt, "gt"));

    CloseWriter();

    // Verify channel metadata
    std::ifstream file(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(file).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());

    bool found_channel = false;
    for (const auto& [id, channel] : mcap_reader.channels()) {
        if (channel->topic == "gt") {
            found_channel = true;
            EXPECT_TRUE(channel->metadata.find("net.asam.osi.trace.channel.osi_version") != channel->metadata.end());
            EXPECT_TRUE(channel->metadata.find("net.asam.osi.trace.channel.protobuf_version") != channel->metadata.end());
        }
    }
    EXPECT_TRUE(found_channel);

    mcap_reader.close();
}

TEST_F(MCAPTraceFileChannelTest, AddCustomChannelAndWriteRoundtrip) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    const std::string schema_json = R"({"type":"object","properties":{"speed":{"type":"number"}}})";
    const std::unordered_map<std::string, std::string> metadata = {
        {"net.asam.osi.trace.additional-data-channel.role", "other"},
        {"net.asam.osi.trace.additional-data-channel.mime-type", "application/json"},
    };
    const auto channel_id = osi_channel.AddCustomChannel("vehicle/status", "json", "vehicle.Status", "jsonschema", schema_json, metadata);
    EXPECT_GT(channel_id, 0);

    const std::string payload1 = R"({"speed":50})";
    const std::string payload2 = R"({"speed":60})";
    ASSERT_TRUE(osi_channel.WriteCustomMessage("vehicle/status", reinterpret_cast<const std::byte*>(payload1.data()), payload1.size(), 5'000'000'000));
    ASSERT_TRUE(osi_channel.WriteCustomMessage("vehicle/status", reinterpret_cast<const std::byte*>(payload2.data()), payload2.size(), 6'000'000'000, mcap::Timestamp{0}, 42));

    CloseWriter();

    std::ifstream file(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(file).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());
    ASSERT_TRUE(mcap_reader.statistics().has_value());
    EXPECT_EQ(mcap_reader.statistics()->messageCount, 2U);

    struct RecordedMessage {
        std::string payload;
        mcap::Timestamp log_time = 0;
        mcap::Timestamp publish_time = 0;
        uint32_t sequence = 0;
    };

    std::vector<RecordedMessage> recorded;
    for (const auto& msg_view : mcap_reader.readMessages()) {
        ASSERT_NE(msg_view.channel, nullptr);
        ASSERT_NE(msg_view.schema, nullptr);
        EXPECT_EQ(msg_view.channel->topic, "vehicle/status");
        EXPECT_EQ(msg_view.channel->messageEncoding, "json");
        EXPECT_EQ(msg_view.channel->metadata.at("net.asam.osi.trace.additional-data-channel.role"), "other");
        EXPECT_EQ(msg_view.channel->metadata.at("net.asam.osi.trace.additional-data-channel.mime-type"), "application/json");
        EXPECT_EQ(msg_view.channel->metadata.count("net.asam.osi.trace.channel.osi_version"), 0U);
        EXPECT_EQ(msg_view.schema->name, "vehicle.Status");
        EXPECT_EQ(msg_view.schema->encoding, "jsonschema");
        const std::string read_schema(reinterpret_cast<const char*>(msg_view.schema->data.data()), msg_view.schema->data.size());
        EXPECT_EQ(read_schema, schema_json);

        RecordedMessage entry{
            std::string(reinterpret_cast<const char*>(msg_view.message.data), msg_view.message.dataSize),
            msg_view.message.logTime,
            msg_view.message.publishTime,
            msg_view.message.sequence,
        };
        recorded.push_back(std::move(entry));
    }
    ASSERT_EQ(recorded.size(), 2U);
    EXPECT_EQ(recorded[0].payload, payload1);
    EXPECT_EQ(recorded[0].log_time, 5'000'000'000U);
    EXPECT_EQ(recorded[0].publish_time, 5'000'000'000U);
    EXPECT_EQ(recorded[0].sequence, 0U);
    EXPECT_EQ(recorded[1].payload, payload2);
    EXPECT_EQ(recorded[1].log_time, 6'000'000'000U);
    EXPECT_EQ(recorded[1].publish_time, 0U);
    EXPECT_EQ(recorded[1].sequence, 42U);
    mcap_reader.close();
}

TEST_F(MCAPTraceFileChannelTest, AddCustomChannelSchemaLessAndEmptyPayload) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    const auto channel_id = osi_channel.AddCustomChannel("raw/opaque", "application/octet-stream");
    EXPECT_GT(channel_id, 0);

    // Empty payload with nullptr data pointer must succeed safely
    ASSERT_TRUE(osi_channel.WriteCustomMessage("raw/opaque", nullptr, 0, 0));

    CloseWriter();

    std::ifstream file(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(file).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());
    EXPECT_TRUE(mcap_reader.schemas().empty());
    ASSERT_EQ(mcap_reader.channels().size(), 1U);
    EXPECT_EQ(mcap_reader.channels().begin()->second->schemaId, 0U);
    ASSERT_TRUE(mcap_reader.statistics().has_value());
    EXPECT_EQ(mcap_reader.statistics()->messageCount, 1U);
    mcap_reader.close();
}

TEST_F(MCAPTraceFileChannelTest, AddCustomChannelDeduplicatesSchemas) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    const auto ch1 = osi_channel.AddCustomChannel("lidar/front", "ros1", "sensor_msgs/PointCloud2", "ros1msg", "Header header");
    const auto ch2 = osi_channel.AddCustomChannel("lidar/rear", "ros1", "sensor_msgs/PointCloud2", "ros1msg", "Header header");
    EXPECT_NE(ch1, ch2);

    const std::string payload = "pts";
    ASSERT_TRUE(osi_channel.WriteCustomMessage("lidar/front", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1));
    ASSERT_TRUE(osi_channel.WriteCustomMessage("lidar/rear", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 2));

    CloseWriter();

    std::ifstream file(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(file).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());
    EXPECT_EQ(mcap_reader.schemas().size(), 1U);
    EXPECT_EQ(mcap_reader.channels().size(), 2U);
    mcap_reader.close();
}

TEST_F(MCAPTraceFileChannelTest, AddCustomChannelValidationAndDuplicates) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    EXPECT_THROW(osi_channel.AddCustomChannel("", "json"), std::invalid_argument);
    EXPECT_THROW(osi_channel.AddCustomChannel("topic", ""), std::invalid_argument);
    EXPECT_THROW(osi_channel.AddCustomChannel("topic", "json", "", "jsonschema", ""), std::invalid_argument);
    EXPECT_THROW(osi_channel.AddCustomChannel("topic", "json", "", "", "{}"), std::invalid_argument);
    EXPECT_THROW(osi_channel.AddCustomChannel("topic", "json", "MySchema", "", "{}"), std::invalid_argument);

    osi_channel.AddCustomChannel("custom/a", "json");
    EXPECT_THROW(osi_channel.AddCustomChannel("custom/a", "json"), std::runtime_error);
    EXPECT_THROW(osi_channel.AddChannel("custom/a", osi3::GroundTruth::descriptor()), std::runtime_error);

    osi_channel.AddChannel("osi/gt", osi3::GroundTruth::descriptor());
    EXPECT_THROW(osi_channel.AddCustomChannel("osi/gt", "json"), std::runtime_error);

    CloseWriter();
}

TEST_F(MCAPTraceFileChannelTest, ResetWithFreshWriterAvoidsLeakingPriorSchemasAndChannels) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    osi_channel.AddChannel("shared/topic", osi3::GroundTruth::descriptor());
    osi_channel.AddCustomChannel("custom/only_in_file1", "json", "Telemetry", "jsonschema", R"({"type":"object"})");
    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    ASSERT_TRUE(osi_channel.WriteMessage(gt, "shared/topic"));
    CloseWriter();

    const auto second_file = test_file_.parent_path() / ("reset_fresh_" + test_file_.filename().string());
    std::ofstream second_stream(second_file, std::ios::binary);
    ASSERT_TRUE(second_stream.is_open());
    mcap::McapWriter fresh_writer;
    fresh_writer.open(second_stream, mcap::McapWriterOptions("protobuf"));
    osi_channel.Reset(fresh_writer);

    ASSERT_GT(osi_channel.AddCustomChannel("shared/topic", "json"), 0);
    const std::string payload = R"({"v":2})";
    ASSERT_TRUE(osi_channel.WriteCustomMessage("shared/topic", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 2));
    fresh_writer.close();
    second_stream.close();

    std::ifstream in(second_file, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(in).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());
    EXPECT_TRUE(mcap_reader.schemas().empty());
    ASSERT_EQ(mcap_reader.channels().size(), 1U);
    EXPECT_EQ(mcap_reader.channels().begin()->second->topic, "shared/topic");
    EXPECT_EQ(mcap_reader.channels().begin()->second->messageEncoding, "json");
    ASSERT_TRUE(mcap_reader.statistics().has_value());
    EXPECT_EQ(mcap_reader.statistics()->channelCount, 1U);
    EXPECT_EQ(mcap_reader.statistics()->schemaCount, 0U);
    mcap_reader.close();
    in.close();
    osi3::testing::SafeRemoveTestFile(second_file);
}

TEST_F(MCAPTraceFileChannelTest, WriteCustomMessageErrorAndCrossChannelGuards) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    osi_channel.AddChannel("osi/gt", osi3::GroundTruth::descriptor());
    osi_channel.AddCustomChannel("custom/json", "json");

    const std::string payload = R"({"ok":true})";
    const auto* data = reinterpret_cast<const std::byte*>(payload.data());

    EXPECT_FALSE(osi_channel.WriteCustomMessage("", data, payload.size(), 1));
    EXPECT_FALSE(osi_channel.WriteCustomMessage("nonexistent", data, payload.size(), 1));
    EXPECT_FALSE(osi_channel.WriteCustomMessage("custom/json", nullptr, 4, 1));
    EXPECT_FALSE(osi_channel.WriteCustomMessage("osi/gt", data, payload.size(), 1));

    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    EXPECT_FALSE(osi_channel.WriteMessage(gt, "custom/json"));
    EXPECT_FALSE(osi_channel.WriteMessage(static_cast<const google::protobuf::Message&>(gt), "custom/json"));

    CloseWriter();
}

TEST_F(MCAPTraceFileChannelTest, MixedOSIAndCustomChannelsPreservesOsiVersionRange) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    osi_channel.AddChannel("osi/gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", "3.5.0"}});
    osi_channel.AddCustomChannel("custom/json", "json", "vehicle.Status", "jsonschema", R"({"type":"object"})");
    osi_channel.AddCustomChannel("custom/opaque", "application/octet-stream");

    auto file_meta = osi3::MCAPTraceFileChannel::PrepareRequiredFileMetadata();
    osi_channel.FillOsiVersionRange(file_meta);
    EXPECT_EQ(file_meta.metadata["min_osi_version"], "3.5.0");
    EXPECT_EQ(file_meta.metadata["max_osi_version"], "3.5.0");
    ASSERT_EQ(mcap_writer_.write(file_meta).code, mcap::StatusCode::Success);

    osi3::GroundTruth gt;
    gt.mutable_timestamp()->set_seconds(1);
    ASSERT_TRUE(osi_channel.WriteMessage(gt, "osi/gt"));

    const std::string payload = R"({"speed":42})";
    ASSERT_TRUE(osi_channel.WriteCustomMessage("custom/json", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1'000'000'000));
    ASSERT_TRUE(osi_channel.WriteCustomMessage("custom/opaque", reinterpret_cast<const std::byte*>(payload.data()), payload.size(), 1'500'000'000));

    CloseWriter();

    osi3::MCAPTraceFileReader reader;
    reader.SetSkipIncompatibleMessages(true);
    reader.SetLogIncompatibleMessages(false);
    ASSERT_TRUE(reader.Open(test_file_));
    const auto result = reader.ReadMessage();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->status, osi3::ReadStatus::kOk);
    EXPECT_EQ(result->channel_name, "osi/gt");
    EXPECT_FALSE(reader.ReadMessage().has_value());
    reader.Close();
}

TEST_F(MCAPTraceFileChannelTest, AddChannelRejectsMalformedMandatoryMetadataWithoutLeakingSchema) {
    OpenWriter();

    osi3::MCAPTraceFileChannel osi_channel(mcap_writer_);
    EXPECT_THROW(osi_channel.AddChannel("", osi3::GroundTruth::descriptor()), std::invalid_argument);
    EXPECT_THROW(osi_channel.AddChannel("osi/gt", nullptr), std::invalid_argument);

    for (const char* bad_version : {"", "not-a-version", "3.8", "3.8.0-rc1", "03.8.0", "v3.8.0", "4294967296.0.0"}) {
        EXPECT_THROW(osi_channel.AddChannel("osi/gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.osi_version", bad_version}}), std::invalid_argument)
            << "osi_version=" << bad_version;
        EXPECT_THROW(osi_channel.AddChannel("osi/gt", osi3::GroundTruth::descriptor(), {{"net.asam.osi.trace.channel.protobuf_version", bad_version}}), std::invalid_argument)
            << "protobuf_version=" << bad_version;
    }

    CloseWriter();

    std::ifstream in(test_file_, std::ios::binary);
    mcap::McapReader mcap_reader;
    ASSERT_TRUE(mcap_reader.open(in).ok());
    ASSERT_TRUE(mcap_reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan).ok());
    EXPECT_TRUE(mcap_reader.schemas().empty());
    EXPECT_TRUE(mcap_reader.channels().empty());
    mcap_reader.close();
    in.close();
}
