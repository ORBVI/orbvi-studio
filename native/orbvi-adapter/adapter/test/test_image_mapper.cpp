#include "orbvi_studio/image_mapper.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "orbvi_sdk/image.hpp"
#include "orbvi_sdk/raw_atlas_contract.hpp"

namespace {

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

orbvi_sdk::FrameView MakeView(
    orbvi_sdk::StreamId stream,
    std::uint64_t timestamp_ns,
    const orbvi_sdk::MetadataMap& metadata,
    const std::vector<std::uint8_t>& payload) {
  orbvi_sdk::FrameView view;
  view.stream_id = stream;
  view.format = orbvi_sdk::ExpectedFormatForStream(stream);
  view.compression = orbvi_sdk::IsImageStream(stream)
                         ? orbvi_sdk::Compression::Mjpeg
                         : orbvi_sdk::Compression::None;
  view.timestamp_ns = timestamp_ns;
  view.frame_id = stream == orbvi_sdk::StreamId::RawFisheye
                      ? "orbvi/raw_fisheye"
                      : "orbvi/rectified_fisheye";
  view.metadata = &metadata;
  view.payload_data = payload.data();
  view.payload_size = payload.size();
  return view;
}

std::vector<std::uint8_t> DecodeBase64(std::string_view encoded) {
  static constexpr std::string_view alphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::vector<std::uint8_t> decoded;
  std::uint32_t value = 0;
  int bits = -8;
  for (const char character : encoded) {
    if (character == '=') {
      break;
    }
    const auto position = alphabet.find(character);
    if (position == std::string_view::npos) {
      continue;
    }
    value = (value << 6U) | static_cast<std::uint32_t>(position);
    bits += 6;
    if (bits >= 0) {
      decoded.push_back(static_cast<std::uint8_t>((value >> bits) & 0xff));
      bits -= 8;
    }
  }
  return decoded;
}

orbvi_sdk::OwnedFrame MakeRectifiedAtlasV2Fixture() {
  static constexpr std::string_view kLeftAtlasBase64 =
      "/9j/4AAQSkZJRgABAQAAAQABAAD/"
      "2wBDAAMCAgMCAgMDAwMEAwMEBQgFBQQEBQoHBwYIDAoMDAsKCwsNDhIQDQ4RDgsLEBYQERMU"
      "FRUVDA8XGBYUGBIUFRT/"
      "2wBDAQMEBAUEBQkFBQkUDQsNFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQU"
      "FBQUFBQUFBQUFBQUFBT/wAARCAQAAUADASIAAhEBAxEB/"
      "8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/"
      "8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM"
      "2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4e"
      "XqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2"
      "uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/"
      "8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVY"
      "nLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3e"
      "Hl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2"
      "Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwDxKiiivyo/"
      "v0KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAPpKiiivyw/"
      "wALQooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACi"
      "iigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAoooo"
      "AKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA+D6KKK/"
      "wBpT+"
      "rQooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA/"
      "Uiiiiv8Jz99CiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiig"
      "AooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKK"
      "KKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigD/2Q==";
  static constexpr std::string_view kRightAtlasBase64 =
      "/9j/4AAQSkZJRgABAQAAAQABAAD/"
      "2wBDAAMCAgMCAgMDAwMEAwMEBQgFBQQEBQoHBwYIDAoMDAsKCwsNDhIQDQ4RDgsLEBYQERMU"
      "FRUVDA8XGBYUGBIUFRT/"
      "2wBDAQMEBAUEBQkFBQkUDQsNFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQU"
      "FBQUFBQUFBQUFBQUFBT/wAARCAQAAUADASIAAhEBAxEB/"
      "8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/"
      "8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM"
      "2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4e"
      "XqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2"
      "uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/"
      "8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVY"
      "nLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3e"
      "Hl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2"
      "Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwDoKKKK/"
      "eD+"
      "LwooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiii"
      "gAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAK"
      "KKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA8Mooor9DP9cAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACii"
      "igAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA"
      "KKKKACiiigAooooAKKKKACiiigAooooA9Dooor/"
      "Lk9sKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAo"
      "oooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKK"
      "ACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAPY6KKK+"
      "HP8vwooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKAC"
      "iiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooo"
      "oAKKKKACiiigAooooAKKKKACiiigAooooAKKKKACiiigAooooA//Z";
  const auto left_atlas = DecodeBase64(kLeftAtlasBase64);
  const auto right_atlas = DecodeBase64(kRightAtlasBase64);
  orbvi_sdk::OwnedFrame frame;
  frame.header.stream_id = orbvi_sdk::StreamId::RectifiedFisheye;
  frame.header.format = orbvi_sdk::FrameFormat::RectifiedMjpegBundle;
  frame.header.compression = orbvi_sdk::Compression::Mjpeg;
  frame.header.timestamp_ns = 123456789U;
  frame.frame_id = "orbvi/rectified_fisheye";
  frame.payload.insert(frame.payload.end(), left_atlas.begin(),
                       left_atlas.end());
  frame.payload.insert(frame.payload.end(), right_atlas.begin(),
                       right_atlas.end());
  frame.metadata = {
      {"sdk_device_model", "orbvi-4v"},
      {"sdk_hardware_profile", "rk3588"},
      {"payload_size", std::to_string(frame.payload.size())},
      {"bundle_type", "RECTIFIED_FISHEYE_ATLAS_BUNDLE_V2"},
      {"layout", "side_major_2x4_320x256"},
      {"image_count", "8"},
      {"entry_count", "2"},
      {"atlas_count", "2"},
      {"width", "320"},
      {"height", "256"},
      {"atlas_width", "320"},
      {"atlas_height", "1024"},
      {"calibration_version", "fixture-v2"},
      {"calibration_hash", "fixture-hash-v2"},
  };
  for (std::size_t atlas_index = 0; atlas_index < 2; ++atlas_index) {
    const std::string prefix =
        "rectified_atlas." + std::to_string(atlas_index) + ".";
    frame.metadata[prefix + "side"] = atlas_index == 0 ? "left" : "right";
    frame.metadata[prefix + "width"] = "320";
    frame.metadata[prefix + "height"] = "1024";
    frame.metadata[prefix + "payload_offset"] =
        atlas_index == 0 ? "0" : std::to_string(left_atlas.size());
    frame.metadata[prefix + "payload_size"] = std::to_string(
        atlas_index == 0 ? left_atlas.size() : right_atlas.size());
    frame.metadata[prefix + "timestamp_ns"] = "123456789";
  }
  for (std::size_t index = 0; index < 8; ++index) {
    const auto identity = orbvi_sdk::RectifiedImageIdentityForIndex(index);
    Expect(identity.has_value(), "fixed rectified fixture identity must exist");
    const std::string prefix = "rectified." + std::to_string(index) + ".";
    frame.metadata[prefix + "pair_id"] = std::to_string(identity->pair_id);
    frame.metadata[prefix + "side"] = identity->side;
    frame.metadata[prefix + "pair_direction"] = identity->pair_direction;
    frame.metadata[prefix + "source_camera_direction"] =
        identity->source_camera_direction;
    frame.metadata[prefix + "atlas_index"] = index % 2 == 0 ? "0" : "1";
    frame.metadata[prefix + "source_roi_x"] = "0";
    frame.metadata[prefix + "source_roi_y"] = std::to_string((index / 2) * 256);
    frame.metadata[prefix + "width"] = "320";
    frame.metadata[prefix + "height"] = "256";
    frame.metadata[prefix + "timestamp_ns"] = "123456789";
  }
  return frame;
}

orbvi_sdk::OwnedFrame MakeRectifiedV1Fixture() {
  auto atlas = MakeRectifiedAtlasV2Fixture();
  auto extracted = orbvi_sdk::ExtractRectifiedCompressedImages(atlas.view());
  if (!extracted.ok()) {
    Expect(false, "V2 fixture must produce lossless JPEG crops: " +
                      extracted.error().message);
  }

  orbvi_sdk::OwnedFrame frame;
  frame.header.stream_id = orbvi_sdk::StreamId::RectifiedFisheye;
  frame.header.format = orbvi_sdk::FrameFormat::RectifiedMjpegBundle;
  frame.header.compression = orbvi_sdk::Compression::Mjpeg;
  frame.header.timestamp_ns = 223456789U;
  frame.frame_id = "orbvi/rectified_fisheye";
  frame.metadata = {
      {"sdk_device_model", "orbvi-4v"},
      {"sdk_hardware_profile", "rk3588"},
      {"bundle_type", "RECTIFIED_FISHEYE_BUNDLE"},
      {"image_count", "8"},
      {"entry_count", "8"},
      {"width", "320"},
      {"height", "256"},
      {"calibration_version", "fixture-v1"},
      {"calibration_hash", "fixture-hash-v1"},
  };
  for (std::size_t index = 0; index < 8; ++index) {
    Expect(extracted.value().images[index].has_value(),
           "V2 fixture crop must contain every logical image");
    const auto &image = *extracted.value().images[index];
    const std::size_t offset = frame.payload.size();
    frame.payload.insert(frame.payload.end(), image.jpeg_data(),
                         image.jpeg_data() + image.jpeg_size());
    const std::string prefix = "rectified." + std::to_string(index) + ".";
    frame.metadata[prefix + "pair_id"] = std::to_string(image.identity.pair_id);
    frame.metadata[prefix + "side"] = image.identity.side;
    frame.metadata[prefix + "pair_direction"] = image.identity.pair_direction;
    frame.metadata[prefix + "source_camera_direction"] =
        image.identity.source_camera_direction;
    frame.metadata[prefix + "payload_offset"] = std::to_string(offset);
    frame.metadata[prefix + "payload_size"] = std::to_string(image.jpeg_size());
    frame.metadata[prefix + "timestamp_ns"] = "223456789";
  }
  frame.metadata["payload_size"] = std::to_string(frame.payload.size());
  return frame;
}

void TestRawBundleUsesCameraTopics() {
  orbvi_sdk::MetadataMap metadata{
      {"sdk_device_model", "orbvi-4v"},
      {"sdk_hardware_profile", "rk3588"},
      {"bundle_type", "RAW_MJPEG_BUNDLE"},
      {"camera_count", "2"},
      {"image_count", "2"},
      {"entry_count", "2"},
      {"payload_size", "5"},
      {"camera.0.width", "1"},
      {"camera.0.height", "1"},
      {"camera.0.payload_offset", "0"},
      {"camera.0.payload_size", "2"},
      {"camera.0.timestamp_ns", "101"},
      {"camera.0.camera_id", "3"},
      {"camera.0.source_frame_id", "orbvi/raw/camera_3"},
      {"camera.1.width", "1"},
      {"camera.1.height", "1"},
      {"camera.1.payload_offset", "2"},
      {"camera.1.payload_size", "3"},
      {"camera.1.timestamp_ns", "102"},
      {"camera.1.camera_id", "2"},
      {"camera.1.source_frame_id", "orbvi/raw/camera_2"},
  };
  const std::vector<std::uint8_t> payload{1, 2, 3, 4, 5};
  const auto result = orbvi_studio::MapCompressedImages(
      MakeView(orbvi_sdk::StreamId::RawFisheye, 100, metadata, payload));

  Expect(result.error.empty(), "valid raw bundle should not report an error");
  Expect(result.images.size() == 2,
         "raw bundle should split into camera images");
  Expect(result.images[0].topic == "/orbvi/raw/front/image/compressed",
      "raw camera direction should come from the SDK product contract");
  Expect(result.images[0].frame_id == "orbvi/raw/camera_3",
         "raw frame id should be preserved");
  Expect(result.images[0].timestamp_ns == 101,
         "per-camera timestamp should be used");
  Expect(result.images[1].payload_size() == 3 &&
          result.images[1].payload_data() == payload.data() + 2,
         "raw payload slice should borrow the SDK frame without an "
         "intermediate copy");
  Expect(std::vector<std::uint8_t>(result.images[1].payload_data(),
                                   result.images[1].payload_data() +
                                       result.images[1].payload_size()) ==
          std::vector<std::uint8_t>({3, 4, 5}),
      "raw payload slice should be exact");
}

void TestRectifiedBundleUsesDirectionTopics() {
  const auto fixture = MakeRectifiedV1Fixture();
  const auto result = orbvi_studio::MapCompressedImages(fixture.view());

  const std::vector<std::string> expected_topics{
      "/orbvi/rectified/front/left/image/compressed",
      "/orbvi/rectified/front/right/image/compressed",
      "/orbvi/rectified/right/left/image/compressed",
      "/orbvi/rectified/right/right/image/compressed",
      "/orbvi/rectified/rear/left/image/compressed",
      "/orbvi/rectified/rear/right/image/compressed",
      "/orbvi/rectified/left/left/image/compressed",
      "/orbvi/rectified/left/right/image/compressed",
  };
  Expect(result.error.empty(),
         "valid rectified bundle should not report an error");
  Expect(result.images.size() == expected_topics.size(),
         "rectified bundle should split into 8 images");
  for (std::size_t index = 0; index < expected_topics.size(); ++index) {
    Expect(result.images[index].topic == expected_topics[index],
           "rectified topic order should match ROS bridge");
    Expect(result.images[index].timestamp_ns == 223456789U,
           "rectified entry timestamp should be used");
    Expect(result.images[index].borrowed_data != nullptr &&
               result.images[index].data.empty(),
           "V1 rectified JPEG should remain a borrowed low-copy payload");
  }
}

void TestMissingRectifiedDirectionMetadataIsRejected() {
  auto fixture = MakeRectifiedV1Fixture();
  fixture.metadata.erase("rectified.1.pair_direction");
  const auto result = orbvi_studio::MapCompressedImages(fixture.view());
  Expect(!result.error.empty(), "missing rectified direction must fail closed");
  Expect(result.images.empty(),
         "missing rectified direction must publish nothing");
}

void TestContradictoryRectifiedMetadataIsRejected() {
  auto fixture = MakeRectifiedV1Fixture();
  fixture.metadata["rectified.1.pair_direction"] = "rear";
  const auto result = orbvi_studio::MapCompressedImages(fixture.view());

  Expect(!result.error.empty(),
         "contradictory Core direction metadata should report an error");
  Expect(result.images.empty(),
         "contradictory Core direction metadata must not publish an image");
}

void TestAtlasV2UsesTypedLosslessCropsAndTopicDemand() {
  const auto fixture = MakeRectifiedAtlasV2Fixture();
  for (std::size_t index = 0; index < 8; ++index) {
    const std::string prefix = "rectified." + std::to_string(index) + ".";
    Expect(fixture.metadata.find(prefix + "payload_offset") ==
                   fixture.metadata.end() &&
               fixture.metadata.find(prefix + "payload_size") ==
                   fixture.metadata.end(),
           "V2 logical ROI fixture must not contain V1 JPEG payload fields");
  }

  const auto all = orbvi_studio::MapCompressedImages(fixture.view());
  const std::vector<std::string> expected_topics{
      "/orbvi/rectified/front/left/image/compressed",
      "/orbvi/rectified/front/right/image/compressed",
      "/orbvi/rectified/right/left/image/compressed",
      "/orbvi/rectified/right/right/image/compressed",
      "/orbvi/rectified/rear/left/image/compressed",
      "/orbvi/rectified/rear/right/image/compressed",
      "/orbvi/rectified/left/left/image/compressed",
      "/orbvi/rectified/left/right/image/compressed",
  };
  Expect(all.error.empty(), "valid atlas V2 should map without warning");
  Expect(all.images.size() == 8U, "atlas V2 should expose eight logical JPEGs");
  for (std::size_t index = 0; index < expected_topics.size(); ++index) {
    Expect(all.images[index].topic == expected_topics[index],
           "V2 identity/order must be pair-major");
    Expect(!all.images[index].data.empty(),
           "V2 lossless crop must own its JPEG bytes");
    Expect(all.images[index].borrowed_data == nullptr,
           "V2 must not expose an atlas JPEG as a logical image");
  }

  const std::string requested_topic =
      "/orbvi/rectified/rear/right/image/compressed";
  const auto one = orbvi_studio::MapCompressedImages(
      fixture.view(), [&requested_topic](const std::string &topic) {
        return topic == requested_topic;
      });
  Expect(one.error.empty(), "single requested V2 ROI should map");
  Expect(one.images.size() == 1U, "only the requested V2 ROI may be cropped");
  Expect(one.images[0].topic == requested_topic,
         "requested V2 topic identity must be preserved");
}

void TestAtlasV2InvalidMetadataIsRejected() {
  const auto expect_rejected = [](orbvi_sdk::OwnedFrame fixture) {
    const auto result = orbvi_studio::MapCompressedImages(fixture.view());
    Expect(!result.error.empty(),
           "invalid atlas V2 metadata must report an error");
    Expect(result.images.empty(),
           "invalid atlas V2 metadata must publish nothing");
  };

  auto wrong_count = MakeRectifiedAtlasV2Fixture();
  wrong_count.metadata["atlas_count"] = "1";
  expect_rejected(std::move(wrong_count));

  auto roi_out_of_bounds = MakeRectifiedAtlasV2Fixture();
  roi_out_of_bounds.metadata["rectified.6.source_roi_y"] = "900";
  expect_rejected(std::move(roi_out_of_bounds));

  auto payload_out_of_bounds = MakeRectifiedAtlasV2Fixture();
  payload_out_of_bounds.metadata["rectified_atlas.1.payload_size"] =
      std::to_string(payload_out_of_bounds.payload.size());
  expect_rejected(std::move(payload_out_of_bounds));

  auto contradictory_direction = MakeRectifiedAtlasV2Fixture();
  contradictory_direction.metadata["rectified.5.pair_direction"] = "front";
  expect_rejected(std::move(contradictory_direction));
}

void TestBoardPanoramaUsesCompressedImageTopic() {
  const orbvi_sdk::MetadataMap metadata{
      {"width", "2048"},
      {"height", "624"},
      {"payload_size", "4"},
  };
  const std::vector<std::uint8_t> payload{0xff, 0xd8, 0xff, 0xd9};
  auto frame = MakeView(
      orbvi_sdk::StreamId::PanoDisplay,
      300,
      metadata,
      payload);
  frame.format = orbvi_sdk::FrameFormat::PanoDisplayJpeg;
  frame.frame_id = "orbvi/panorama";

  const auto result = orbvi_studio::MapCompressedImages(frame);

  Expect(result.error.empty(), "valid board panorama should map");
  Expect(result.images.size() == 1, "board panorama should produce one image");
  Expect(result.images.front().topic == "/orbvi/panorama/image/compressed",
      "board panorama topic should be stable");
  Expect(result.images.front().frame_id == "orbvi/panorama",
      "board panorama frame id should be preserved");
  Expect(result.images.front().payload_size() == payload.size() &&
          result.images.front().payload_data() == payload.data(),
      "board panorama JPEG should pass through without re-encoding");
  Expect(
      result.images.front().data.empty(),
      "board panorama mapping should not allocate an intermediate JPEG copy");
}

void TestBoardBevUsesCompressedImageTopic() {
  const orbvi_sdk::MetadataMap metadata{
      {"width", "1000"},
      {"height", "1000"},
      {"payload_size", "4"},
  };
  const std::vector<std::uint8_t> payload{0xff, 0xd8, 0xff, 0xd9};
  auto frame = MakeView(
      orbvi_sdk::StreamId::BevDisplay,
      301,
      metadata,
      payload);
  frame.format = orbvi_sdk::FrameFormat::BevDisplayJpeg;
  frame.frame_id = "orbvi/bev";

  const auto result = orbvi_studio::MapCompressedImages(frame);

  Expect(result.error.empty(), "valid board BEV should map");
  Expect(result.images.size() == 1, "board BEV should produce one image");
  Expect(result.images.front().topic == "/orbvi/bev/image/compressed",
      "board BEV topic should be stable");
  Expect(result.images.front().frame_id == "orbvi/bev",
      "board BEV frame id should be preserved");
  Expect(result.images.front().payload_size() == payload.size() &&
          result.images.front().payload_data() == payload.data(),
      "board BEV JPEG should pass through without re-encoding");
  Expect(
      result.images.front().data.empty(),
      "board BEV mapping should not allocate an intermediate JPEG copy");
}

orbvi_sdk::OwnedFrame MakeRawAtlas(const std::string& model, bool four_p = false) {
  std::ifstream input(std::string(ORBVI_STUDIO_TEST_FIXTURE_DIR) +
                      "/raw_atlas_2560x2176.jpg", std::ios::binary);
  Expect(input.good(), "raw atlas JPEG fixture must exist");
  orbvi_sdk::OwnedFrame frame;
  frame.header.stream_id = orbvi_sdk::StreamId::RawFisheye;
  frame.header.format = orbvi_sdk::FrameFormat::RawAtlasMjpeg;
  frame.header.compression = orbvi_sdk::Compression::Mjpeg;
  frame.header.timestamp_ns = 123456789;
  frame.frame_id = "orbvi/uvc/raw_fisheye";
  frame.payload.assign(std::istreambuf_iterator<char>(input), {});
  frame.metadata = {
      {"sdk_device_model", model},
      {"layout", four_p ? orbvi_sdk::kFourPRawAtlasLayout : orbvi_sdk::kRawAtlasLayout},
      {"width", "2560"}, {"height", "2176"},
      {"payload_size", std::to_string(frame.payload.size())},
  };
  return frame;
}

void TestRawAtlasUsesSdkProductIdentityAndDemand() {
  auto lite = MakeRawAtlas("orbvi-4v-lite");
  auto mapped = orbvi_studio::MapCompressedImages(lite.view());
  Expect(mapped.error.empty() && mapped.images.size() == 4,
         "Lite raw atlas must produce four lossless SDK crops: " + mapped.error);
  const std::array<std::string, 4> roles{"front", "right", "rear", "left"};
  for (std::size_t i = 0; i < roles.size(); ++i) {
    const auto& image = mapped.images[i];
    Expect(image.topic == "/orbvi/raw/" + roles[i] + "/image/compressed",
           "Lite directions must use SDK physical identities, not RK3588 IDs");
    Expect(!image.data.empty() && image.borrowed_data == nullptr &&
               image.timestamp_ns == lite.header.timestamp_ns,
           "atlas crops must own JPEG bytes and preserve the source timestamp");
  }
  mapped = orbvi_studio::MapCompressedImages(lite.view(), [](const auto& topic) {
    return topic == "/orbvi/raw/left/image/compressed";
  });
  Expect(mapped.error.empty() && mapped.images.size() == 1 &&
             mapped.images[0].topic == "/orbvi/raw/left/image/compressed",
         "only requested raw tiles should be extracted");
  mapped = orbvi_studio::MapCompressedImages(lite.view(), [](const auto&) { return false; });
  Expect(mapped.error.empty() && mapped.images.empty(), "zero demand produces zero crops");

  auto ports = MakeRawAtlas("orbvi-4p", true);
  mapped = orbvi_studio::MapCompressedImages(ports.view());
  Expect(mapped.error.empty() && mapped.images.size() == 4, "4P atlas should map");
  for (std::size_t i = 0; i < mapped.images.size(); ++i)
    Expect(mapped.images[i].topic == "/orbvi/raw/port_" + std::to_string(i) + "/image/compressed",
           "4P ports have no mounting directions");

  lite.metadata.erase("sdk_device_model");
  Expect(!orbvi_studio::MapCompressedImages(lite.view()).error.empty(),
         "normal device input must reject missing product identity");
  mapped = orbvi_studio::MapCompressedImages(lite.view(), {},
      orbvi_studio::ImageIdentityMode::UvcDiagnostic);
  Expect(mapped.error.empty() && mapped.images.size() == 4 &&
             mapped.images[0].topic == "/orbvi/raw/camera_1/image/compressed",
         "explicit UVC diagnostic mode exposes camera numbers, never directions");
  lite.metadata["sdk_device_model"] = "orbvi-4v";
  Expect(!orbvi_studio::MapCompressedImages(lite.view()).error.empty(),
         "Raw Atlas must not be assigned the RK3588 product contract");
  lite.metadata["sdk_device_model"] = "orbvi-4v-lite";
  lite.metadata["width"] = "1280";
  Expect(!orbvi_studio::MapCompressedImages(lite.view()).error.empty(),
         "SDK must reject incorrect raw atlas geometry");
  ports.peer_contract = orbvi_sdk::PeerContract::Legacy0daaf911;
  Expect(!orbvi_studio::MapCompressedImages(ports.view()).error.empty(),
         "old SDK peer contracts are not supported");
}

void TestRawBundleRejectsUnknownAndConflictingIdentity() {
  orbvi_sdk::MetadataMap metadata{
      {"sdk_device_model", "orbvi-4v"}, {"camera_id", "3"},
      {"width", "1"}, {"height", "1"}, {"payload_size", "2"},
  };
  const std::vector<std::uint8_t> bytes{1, 2};
  auto frame = MakeView(orbvi_sdk::StreamId::RawFisheye, 100, metadata, bytes);
  frame.format = orbvi_sdk::FrameFormat::FisheyeMjpeg;
  auto mapped = orbvi_studio::MapCompressedImages(frame);
  Expect(mapped.error.empty() && mapped.images.size() == 1, "known raw identity accepted");
  metadata["sdk_device_model"] = "orbvi-4v-lite";
  mapped = orbvi_studio::MapCompressedImages(frame);
  Expect(mapped.error.empty() && mapped.images[0].topic == "/orbvi/raw/rear/image/compressed",
         "same physical ID has product-specific direction resolved by the SDK");
  metadata["camera_id"] = "5";
  Expect(!orbvi_studio::MapCompressedImages(frame).error.empty(),
         "physical ID outside the selected product must be rejected");
  metadata["sdk_device_model"] = "unknown";
  Expect(!orbvi_studio::MapCompressedImages(frame).error.empty(), "unknown product rejected");
  metadata["sdk_device_model"] = "orbvi-4v";
  metadata["sdk_hardware_profile"] = "4p";
  Expect(!orbvi_studio::MapCompressedImages(frame).error.empty(), "conflicting product rejected");
}

}  // namespace

int main() {
  TestRawBundleUsesCameraTopics();
  TestRawAtlasUsesSdkProductIdentityAndDemand();
  TestRawBundleRejectsUnknownAndConflictingIdentity();
  TestRectifiedBundleUsesDirectionTopics();
  TestMissingRectifiedDirectionMetadataIsRejected();
  TestContradictoryRectifiedMetadataIsRejected();
  TestAtlasV2UsesTypedLosslessCropsAndTopicDemand();
  TestAtlasV2InvalidMetadataIsRejected();
  TestBoardPanoramaUsesCompressedImageTopic();
  TestBoardBevUsesCompressedImageTopic();
  return 0;
}
