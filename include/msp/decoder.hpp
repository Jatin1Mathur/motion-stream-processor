/// @file decoder.hpp
/// @brief Protobuf <-> msp::Batch conversion.
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "msp/types.hpp"

namespace msp {

/// @brief Parses a serialized msp.v1.ImuBatch.
/// @return the batch, or std::nullopt if the bytes are not a valid message.
std::optional<Batch> decode_batch(std::string_view payload);

/// @brief Serializes a batch (used by tests and the benchmark).
std::string encode_batch(const Batch& batch);

/// @brief Extracts the device id from a topic of the form "<prefix>/<device_id>".
/// @return empty string if the topic has no '/' or ends with '/'.
std::string device_from_topic(std::string_view topic);

}  // namespace msp
