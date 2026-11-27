#include "orbvi_studio/recording.hpp"

#include <cctype>
#include <filesystem>
#include <iomanip>
#include <map>
#include <sstream>

namespace orbvi_studio {
namespace {
constexpr const char* kSchema = R"({"$schema":"https://json-schema.org/draft/2020-12/schema","title":"orbvi.RecordingStatus","type":"object","required":["request_id","state","path","message","received_frames","image_messages","imu_messages","dropped_frames","invalid_frames","sdk_receive_drops","reconnects","quality_events","bytes_written","queued_bytes","peak_queued_bytes","active","ready","complete","last_error"],"properties":{"request_id":{"type":"string"},"state":{"type":"string","enum":["idle","starting","recording","stopping","completed","error"]},"path":{"type":"string"},"message":{"type":"string"},"error_code":{"type":"string"},"received_frames":{"type":"integer"},"image_messages":{"type":"integer"},"imu_messages":{"type":"integer"},"dropped_frames":{"type":"integer"},"invalid_frames":{"type":"integer"},"sdk_receive_drops":{"type":"integer"},"reconnects":{"type":"integer"},"quality_events":{"type":"integer"},"bytes_written":{"type":"integer"},"queued_bytes":{"type":"integer"},"peak_queued_bytes":{"type":"integer"},"active":{"type":"boolean"},"ready":{"type":"boolean"},"complete":{"type":"boolean"},"last_error":{"type":"string"}}})";
std::string Escape(const std::string& value) {
  std::ostringstream out;
  for (const unsigned char ch : value) {
    switch (ch) {
      case '"': out << "\\\""; break;
      case '\\': out << "\\\\"; break;
      case '\n': out << "\\n"; break;
      case '\r': out << "\\r"; break;
      case '\t': out << "\\t"; break;
      default:
        if (ch < 0x20) out << "\\u" << std::hex << std::setw(4)
                           << std::setfill('0') << int(ch) << std::dec;
        else out << char(ch);
    }
  }
  return out.str();
}
// Parse a flat JSON object rather than searching for key substrings inside values.
// Foxglove only sends string fields; reject duplicates and unknown value types.
bool ParseFields(const std::string& json, std::map<std::string, std::string>* fields) {
  std::size_t pos = 0;
  const auto space = [&]() {
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
  };
  const auto quoted = [&](std::string* output) {
    space();
    if (pos >= json.size() || json[pos++] != '"') return false;
    output->clear();
    while (pos < json.size()) {
      const unsigned char ch = json[pos++];
      if (ch == '"') return true;
      if (ch < 0x20) return false;
      if (ch != '\\') { output->push_back(char(ch)); continue; }
      if (pos >= json.size()) return false;
      switch (json[pos++]) {
        case '"': output->push_back('"'); break;
        case '\\': output->push_back('\\'); break;
        case '/': output->push_back('/'); break;
        case 'n': output->push_back('\n'); break;
        case 'r': output->push_back('\r'); break;
        case 't': output->push_back('\t'); break;
        default: return false;
      }
    }
    return false;
  };
  space();
  if (pos >= json.size() || json[pos++] != '{') return false;
  space();
  if (pos < json.size() && json[pos] == '}') { ++pos; space(); return pos == json.size(); }
  while (pos < json.size()) {
    std::string key, value;
    if (!quoted(&key)) return false;
    space();
    if (pos >= json.size() || json[pos++] != ':' || !quoted(&value) ||
        !fields->emplace(std::move(key), std::move(value)).second) return false;
    space();
    if (pos < json.size() && json[pos] == '}') { ++pos; space(); return pos == json.size(); }
    if (pos >= json.size() || json[pos++] != ',') return false;
  }
  return false;
}
}  // namespace

RecordingCommandResult ParseRecordingCommand(const std::string& payload) {
  RecordingCommandResult result;
  std::map<std::string, std::string> fields;
  if (payload.size() > 8192 || !ParseFields(payload, &fields) ||
      !fields.count("action") || !fields.count("request_id")) {
    result.error = "录包命令无效";
    return result;
  }
  result.value.action = fields["action"];
  result.value.request_id = fields["request_id"];
  if ((result.value.action != "start" && result.value.action != "stop") ||
      result.value.request_id.empty() || result.value.request_id.size() > 128) {
    result.error = "录包命令无效";
    return result;
  }
  if (result.value.action == "start") {
    result.value.path = fields["path"];
    if (!fields.count("path") || result.value.path.size() > 4096 ||
        !std::filesystem::path(result.value.path).is_absolute() ||
        std::filesystem::path(result.value.path).extension() != ".mcap" ||
        std::filesystem::path(result.value.path).filename() == ".mcap") {
      result.error = "请输入本地绝对路径，文件名须以 .mcap 结尾";
      return result;
    }
  }
  result.ok = true;
  return result;
}

EncodedMessage EncodeRecordingStatus(const RecordingStatus& s) {
  std::ostringstream out;
  out << "{\"request_id\":\"" << Escape(s.request_id)
      << "\",\"state\":\"" << Escape(s.state)
      << "\",\"path\":\"" << Escape(s.path)
      << "\",\"message\":\"" << Escape(s.message)
      << "\",\"error_code\":\"" << Escape(s.error_code) << '"'
      << ",\"received_frames\":" << s.received_frames
      << ",\"image_messages\":" << s.image_messages
      << ",\"imu_messages\":" << s.imu_messages
      << ",\"dropped_frames\":" << s.dropped_frames
      << ",\"invalid_frames\":" << s.invalid_frames
      << ",\"sdk_receive_drops\":" << s.sdk_receive_drops
      << ",\"reconnects\":" << s.reconnects
      << ",\"quality_events\":" << s.quality_events
      << ",\"bytes_written\":" << s.bytes_written
      << ",\"queued_bytes\":" << s.queued_bytes
      << ",\"peak_queued_bytes\":" << s.peak_queued_bytes
      << ",\"active\":" << (s.active ? "true" : "false")
      << ",\"ready\":" << (s.ready ? "true" : "false")
      << ",\"complete\":" << (s.complete ? "true" : "false")
      << ",\"last_error\":\"" << Escape(s.last_error) << "\"}";
  return {kRecordingStatusTopic, kRecordingStatusSchema, kSchema,
          out.str(), s.timestamp_ns};
}
std::uint64_t RecordingCommandInbox::Key(std::uint32_t client, std::uint32_t channel) {
  return (std::uint64_t(client) << 32) | channel;
}
bool RecordingCommandInbox::RegisterChannel(std::uint32_t client, std::uint32_t channel,
    std::string_view topic, std::string_view schema, std::string_view encoding) {
  const bool accepted = topic == kRecordingCommandTopic &&
      schema == kRecordingCommandSchema && encoding == "json";
  std::lock_guard<std::mutex> lock(mutex_);
  if (accepted) channels_.insert(Key(client, channel));
  else channels_.erase(Key(client, channel));
  return accepted;
}
void RecordingCommandInbox::UnregisterChannel(std::uint32_t client, std::uint32_t channel) {
  std::lock_guard<std::mutex> lock(mutex_);
  channels_.erase(Key(client, channel));
}
void RecordingCommandInbox::ReceiveMessage(std::uint32_t client, std::uint32_t channel,
                                           std::string_view payload) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (channels_.count(Key(client, channel))) latest_ = ParseRecordingCommand(std::string(payload));
}
std::optional<RecordingCommandResult> RecordingCommandInbox::TakeLatest() {
  std::lock_guard<std::mutex> lock(mutex_);
  auto result = std::move(latest_);
  latest_.reset();
  return result;
}
}  // namespace orbvi_studio
