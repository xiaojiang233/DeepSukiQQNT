#include "deepsuki/qqnt/onebot11/cq_codec.hpp"

#include <charconv>

namespace deepsuki::qqnt::onebot11 {
namespace {

uint64_t parseU64Safe(std::string_view s) noexcept {
    if (s.empty()) {
        return 0;
    }
    uint64_t out = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        return 0;
    }
    return out;
}

std::string jsonFieldAsString(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key)) {
        return {};
    }
    const auto& v = obj.at(key);
    if (v.is_string()) {
        return v.get<std::string>();
    }
    if (v.is_number_integer()) {
        return std::to_string(v.get<int64_t>());
    }
    if (v.is_number_unsigned()) {
        return std::to_string(v.get<uint64_t>());
    }
    if (v.is_boolean()) {
        return v.get<bool>() ? "1" : "0";
    }
    if (v.is_object() || v.is_array()) {
        return v.dump();
    }
    return {};
}

uint64_t jsonFieldAsU64(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key)) {
        return 0;
    }
    const auto& v = obj.at(key);
    if (v.is_number_unsigned()) {
        return v.get<uint64_t>();
    }
    if (v.is_number_integer()) {
        const auto val = v.get<int64_t>();
        return val >= 0 ? static_cast<uint64_t>(val) : 0ULL;
    }
    if (v.is_string()) {
        return parseU64Safe(v.get<std::string>());
    }
    return 0;
}

std::expected<protocol::MessageSegment, std::string> parseOneSegmentObject(const nlohmann::json& item) {
    if (!item.is_object() || !item.contains("type") || !item.at("type").is_string()) {
        return std::unexpected(std::string("Message segment must be an object with string 'type'"));
    }
    const std::string type = item.at("type").get<std::string>();
    const nlohmann::json data = item.contains("data") && item.at("data").is_object()
                                    ? item.at("data")
                                    : nlohmann::json::object();

    if (type == "text") {
        return protocol::MessageSegment::makeText(jsonFieldAsString(data, "text"));
    }
    if (type == "at") {
        const std::string qq = jsonFieldAsString(data, "qq");
        if (qq == "all") {
            return protocol::MessageSegment::makeMentionAll();
        }
        const uint64_t uin = parseU64Safe(qq);
        if (uin == 0) {
            return std::unexpected(std::string("Invalid 'at' qq value"));
        }
        return protocol::MessageSegment::makeMention(uin, {}, jsonFieldAsString(data, "name"));
    }
    if (type == "face") {
        const uint32_t id = static_cast<uint32_t>(jsonFieldAsU64(data, "id"));
        const bool isLarge = jsonFieldAsString(data, "large") == "1" ||
                             (data.contains("large") && data.at("large").is_boolean() && data.at("large").get<bool>());
        const bool isEmoji = jsonFieldAsString(data, "emoji") == "1" ||
                             (data.contains("emoji") && data.at("emoji").is_boolean() && data.at("emoji").get<bool>());
        return protocol::MessageSegment::makeFace(id, isLarge, isEmoji);
    }
    if (type == "reply") {
        const uint64_t seqOrId = jsonFieldAsU64(data, "id");
        if (seqOrId == 0) {
            return std::unexpected(std::string("Invalid 'reply' id"));
        }
        return protocol::MessageSegment::makeReply(
            seqOrId,
            jsonFieldAsU64(data, "qq"),
            {},
            jsonFieldAsU64(data, "time"),
            0,
            jsonFieldAsString(data, "text"));
    }
    if (type == "json") {
        return protocol::MessageSegment::makeLightApp(jsonFieldAsString(data, "data"));
    }
    if (type == "image") {
        protocol::MessageSegment seg;
        seg.kind = protocol::SegmentKind::Image;
        seg.fileId = jsonFieldAsString(data, "file");
        seg.url = jsonFieldAsString(data, "url");
        seg.summary = jsonFieldAsString(data, "summary");
        seg.subType = static_cast<uint32_t>(jsonFieldAsU64(data, "subType"));
        return seg;
    }
    if (type == "record") {
        protocol::MessageSegment seg;
        seg.kind = protocol::SegmentKind::Record;
        seg.fileId = jsonFieldAsString(data, "file");
        seg.url = jsonFieldAsString(data, "url");
        return seg;
    }
    if (type == "video") {
        protocol::MessageSegment seg;
        seg.kind = protocol::SegmentKind::Video;
        seg.fileId = jsonFieldAsString(data, "file");
        seg.url = jsonFieldAsString(data, "url");
        seg.coverRef = jsonFieldAsString(data, "cover");
        if (seg.coverRef.empty()) {
            seg.coverRef = jsonFieldAsString(data, "thumb");
        }
        seg.duration = static_cast<uint32_t>(jsonFieldAsU64(data, "duration"));
        return seg;
    }
    if (type == "file") {
        protocol::MessageSegment seg;
        seg.kind = protocol::SegmentKind::File;
        seg.fileId = jsonFieldAsString(data, "file");
        seg.fileName = jsonFieldAsString(data, "name");
        return seg;
    }
    if (type == "mface") {
        protocol::MessageSegment seg;
        seg.kind = protocol::SegmentKind::MarketFace;
        seg.summary = jsonFieldAsString(data, "summary");
        seg.fileId = jsonFieldAsString(data, "emoji_id");
        seg.packageId = static_cast<uint32_t>(jsonFieldAsU64(data, "emoji_package_id"));
        seg.key = jsonFieldAsString(data, "key");
        return seg;
    }
    if (type == "poke") {
        protocol::MessageSegment seg;
        seg.kind = protocol::SegmentKind::Poke;
        seg.busiType = static_cast<uint32_t>(jsonFieldAsU64(data, "type"));
        seg.subType = static_cast<uint32_t>(jsonFieldAsU64(data, "id"));
        seg.targetUin = jsonFieldAsU64(data, "qq");
        return seg;
    }
    if (type == "dice") {
        protocol::MessageSegment seg;
        seg.kind = protocol::SegmentKind::Dice;
        return seg;
    }
    if (type == "rps") {
        protocol::MessageSegment seg;
        seg.kind = protocol::SegmentKind::Rps;
        return seg;
    }
    if (type == "music" || type == "share") {
        const std::string title = jsonFieldAsString(data, "title");
        const std::string url = jsonFieldAsString(data, "url");
        const std::string audio = jsonFieldAsString(data, "audio");
        const std::string image = jsonFieldAsString(data, "image");
        nlohmann::json card = {
            {"app", "com.tencent.structmsg"},
            {"desc", "音乐"},
            {"view", "music"},
            {"ver", "0.0.0.1"},
            {"prompt", "[分享]" + title},
            {"meta",
             {{"music",
               {{"title", title},
                {"desc", jsonFieldAsString(data, "content")},
                {"jumpUrl", url},
                {"musicUrl", audio.empty() ? url : audio},
                {"preview", image},
                {"tag", jsonFieldAsString(data, "type").empty() ? "音乐" : jsonFieldAsString(data, "type")},
                {"appid", 100497308}}}}},
        };
        return protocol::MessageSegment::makeLightApp(card.dump());
    }
    if (type == "contact") {
        const std::string id = jsonFieldAsString(data, "id");
        const bool isGroup = jsonFieldAsString(data, "type") == "group";
        nlohmann::json card = {
            {"app", "com.tencent.contact.lua"},
            {"desc", isGroup ? "群名片" : "推荐好友"},
            {"view", "contact"},
            {"ver", "0.0.0.1"},
            {"prompt", isGroup ? "[群名片]" : "[好友推荐]"},
            {"meta", {{"contact", {{"type", isGroup ? "group" : "friend"}, {"uin", id}}}}},
        };
        return protocol::MessageSegment::makeLightApp(card.dump());
    }
    if (type == "forward" || type == "node") {
        protocol::MessageSegment seg;
        seg.kind = protocol::SegmentKind::Forward;
        if (type == "forward") {
            seg.fileId = jsonFieldAsString(data, "id");
        } else if (data.contains("id") && !data.at("id").is_null()) {
            nlohmann::json node = {{"id", data.at("id")}};
            seg.appPayload = nlohmann::json::array({node}).dump();
        } else {
            nlohmann::json node = {
                {"user_id", jsonFieldAsU64(data, "user_id") == 0 ? jsonFieldAsU64(data, "uin") : jsonFieldAsU64(data, "user_id")},
                {"nickname", jsonFieldAsString(data, "nickname").empty() ? jsonFieldAsString(data, "name") : jsonFieldAsString(data, "nickname")},
                {"content", data.contains("content") ? data.at("content") : nlohmann::json(jsonFieldAsString(data, "content"))},
            };
            seg.appPayload = nlohmann::json::array({node}).dump();
        }
        return seg;
    }
    return std::unexpected("Unsupported OneBot 11 segment type: " + type);
}

nlohmann::json segmentToJson(const protocol::MessageSegment& seg) {
    switch (seg.kind) {
        case protocol::SegmentKind::Text:
            return {{"type", "text"}, {"data", {{"text", seg.text}}}};
        case protocol::SegmentKind::Mention:
            if (seg.mentionAll) {
                return {{"type", "at"}, {"data", {{"qq", "all"}}}};
            }
            return {{"type", "at"}, {"data", {{"qq", std::to_string(seg.targetUin)}}}};
        case protocol::SegmentKind::Face: {
            nlohmann::json data = {{"id", std::to_string(seg.faceId)}};
            if (seg.isEmojiFace) {
                data["raw_type"] = seg.isLargeFace ? "big_emoji" : "small_emoji";
            }
            return {{"type", "face"}, {"data", std::move(data)}};
        }
        case protocol::SegmentKind::Reply:
            return {{"type", "reply"}, {"data", {{"id", std::to_string(seg.replySeq)}}}};
        case protocol::SegmentKind::Image: {
            nlohmann::json data = nlohmann::json::object();
            if (!seg.fileId.empty()) {
                data["file"] = seg.fileId;
            }
            if (!seg.url.empty()) {
                data["url"] = seg.url;
            }
            if (!seg.summary.empty()) {
                data["summary"] = seg.summary;
            }
            if (seg.subType != 0) {
                data["subType"] = seg.subType;
            }
            return {{"type", "image"}, {"data", std::move(data)}};
        }
        case protocol::SegmentKind::Record: {
            nlohmann::json data = nlohmann::json::object();
            if (!seg.fileId.empty()) {
                data["file"] = seg.fileId;
            }
            if (!seg.url.empty()) {
                data["url"] = seg.url;
            }
            return {{"type", "record"}, {"data", std::move(data)}};
        }
        case protocol::SegmentKind::Video: {
            nlohmann::json data = nlohmann::json::object();
            if (!seg.fileId.empty()) {
                data["file"] = seg.fileId;
            }
            if (!seg.url.empty()) {
                data["url"] = seg.url;
            }
            return {{"type", "video"}, {"data", std::move(data)}};
        }
        case protocol::SegmentKind::File: {
            nlohmann::json data = nlohmann::json::object();
            if (!seg.fileId.empty()) {
                data["file"] = seg.fileId;
            }
            if (!seg.fileName.empty()) {
                data["name"] = seg.fileName;
            }
            if (seg.fileSize != 0) {
                data["file_size"] = std::to_string(seg.fileSize);
            }
            return {{"type", "file"}, {"data", std::move(data)}};
        }
        case protocol::SegmentKind::MarketFace:
            return {
                {"type", "mface"},
                {"data",
                 {{"summary", seg.summary},
                  {"emoji_id", seg.fileId},
                  {"emoji_package_id", seg.packageId},
                  {"key", seg.key}}},
            };
        case protocol::SegmentKind::LightApp:
            return {{"type", "json"}, {"data", {{"data", seg.appPayload}}}};
        case protocol::SegmentKind::Poke:
            return {
                {"type", "poke"},
                {"data", {{"type", std::to_string(seg.busiType)}, {"id", std::to_string(seg.subType)}}},
            };
        default:
            return {{"type", "text"}, {"data", {{"text", seg.text}}}};
    }
}

std::string buildCqTag(
    std::string_view type,
    std::initializer_list<std::pair<std::string_view, std::string_view>> params) {
    std::string out = "[CQ:";
    out.append(type);
    for (const auto& [k, v] : params) {
        if (v.empty()) {
            continue;
        }
        out.push_back(',');
        out.append(k);
        out.push_back('=');
        out.append(escapeCqParam(v));
    }
    out.push_back(']');
    return out;
}

}  // namespace

std::string escapeCqText(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
            case '&':
                out.append("&amp;");
                break;
            case '[':
                out.append("&#91;");
                break;
            case ']':
                out.append("&#93;");
                break;
            default:
                out.push_back(c);
                break;
        }
    }
    return out;
}

std::string escapeCqParam(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        switch (c) {
            case '&':
                out.append("&amp;");
                break;
            case '[':
                out.append("&#91;");
                break;
            case ']':
                out.append("&#93;");
                break;
            case ',':
                out.append("&#44;");
                break;
            default:
                out.push_back(c);
                break;
        }
    }
    return out;
}

std::string unescapeCq(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        if (text.substr(i, 5) == "&amp;") {
            out.push_back('&');
            i += 5;
        } else if (text.substr(i, 5) == "&#91;") {
            out.push_back('[');
            i += 5;
        } else if (text.substr(i, 5) == "&#93;") {
            out.push_back(']');
            i += 5;
        } else if (text.substr(i, 5) == "&#44;") {
            out.push_back(',');
            i += 5;
        } else {
            out.push_back(text[i++]);
        }
    }
    return out;
}

std::vector<protocol::MessageSegment> parseCqString(std::string_view input, bool autoEscape) {
    if (autoEscape) {
        if (input.empty()) {
            return {};
        }
        return {protocol::MessageSegment::makeText(std::string(input))};
    }

    std::vector<protocol::MessageSegment> out;
    size_t pos = 0;
    while (pos < input.size()) {
        const size_t start = input.find("[CQ:", pos);
        if (start == std::string_view::npos) {
            if (pos < input.size()) {
                out.push_back(protocol::MessageSegment::makeText(unescapeCq(input.substr(pos))));
            }
            break;
        }

        if (start > pos) {
            out.push_back(
                protocol::MessageSegment::makeText(unescapeCq(input.substr(pos, start - pos))));
        }

        const size_t end = input.find(']', start);
        if (end == std::string_view::npos) {
            out.push_back(protocol::MessageSegment::makeText(unescapeCq(input.substr(start))));
            break;
        }

        const std::string_view inside = input.substr(start + 4, end - (start + 4));
        const size_t firstComma = inside.find(',');
        const std::string_view type =
            (firstComma == std::string_view::npos) ? inside : inside.substr(0, firstComma);

        nlohmann::json data = nlohmann::json::object();
        if (firstComma != std::string_view::npos) {
            size_t kvPos = firstComma + 1;
            while (kvPos < inside.size()) {
                const size_t nextComma = inside.find(',', kvPos);
                const std::string_view token =
                    (nextComma == std::string_view::npos)
                        ? inside.substr(kvPos)
                        : inside.substr(kvPos, nextComma - kvPos);
                const size_t eq = token.find('=');
                if (eq != std::string_view::npos) {
                    const std::string key(token.substr(0, eq));
                    const std::string val = unescapeCq(token.substr(eq + 1));
                    data[key] = val;
                }
                if (nextComma == std::string_view::npos) {
                    break;
                }
                kvPos = nextComma + 1;
            }
        }

        nlohmann::json segObj = {{"type", std::string(type)}, {"data", std::move(data)}};
        auto parsed = parseOneSegmentObject(segObj);
        if (parsed.has_value()) {
            out.push_back(std::move(*parsed));
        } else {
            out.push_back(protocol::MessageSegment::makeText(std::string(input.substr(start, end - start + 1))));
        }
        pos = end + 1;
    }

    return out;
}

std::expected<std::vector<protocol::MessageSegment>, std::string> parseMessageJson(
    const nlohmann::json& messageValue,
    bool autoEscape) {
    if (messageValue.is_string()) {
        return parseCqString(messageValue.get<std::string>(), autoEscape);
    }
    if (messageValue.is_object()) {
        auto seg = parseOneSegmentObject(messageValue);
        if (!seg.has_value()) {
            return std::unexpected(seg.error());
        }
        return std::vector<protocol::MessageSegment>{std::move(*seg)};
    }
    if (messageValue.is_array()) {
        std::vector<protocol::MessageSegment> out;
        out.reserve(messageValue.size());
        for (const auto& item : messageValue) {
            if (item.is_string()) {
                auto parsed = parseCqString(item.get<std::string>(), autoEscape);
                out.insert(
                    out.end(),
                    std::make_move_iterator(parsed.begin()),
                    std::make_move_iterator(parsed.end()));
                continue;
            }
            auto seg = parseOneSegmentObject(item);
            if (!seg.has_value()) {
                return std::unexpected(seg.error());
            }
            out.push_back(std::move(*seg));
        }
        return out;
    }
    return std::unexpected(std::string("'message' must be a string, segment object, or array"));
}

nlohmann::json segmentsToJsonArray(const std::vector<protocol::MessageSegment>& segments) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& seg : segments) {
        arr.push_back(segmentToJson(seg));
    }
    return arr;
}

std::string segmentsToCqString(const std::vector<protocol::MessageSegment>& segments) {
    std::string out;
    for (const auto& seg : segments) {
        switch (seg.kind) {
            case protocol::SegmentKind::Text:
                out.append(escapeCqText(seg.text));
                break;
            case protocol::SegmentKind::Mention: {
                const std::string qq = seg.mentionAll ? "all" : std::to_string(seg.targetUin);
                out.append(buildCqTag("at", {{"qq", qq}}));
                break;
            }
            case protocol::SegmentKind::Face: {
                const std::string id = std::to_string(seg.faceId);
                out.append(buildCqTag("face", {{"id", id}}));
                break;
            }
            case protocol::SegmentKind::Reply: {
                const std::string id = std::to_string(seg.replySeq);
                out.append(buildCqTag("reply", {{"id", id}}));
                break;
            }
            case protocol::SegmentKind::Image:
                out.append(buildCqTag("image", {{"file", seg.fileId}, {"url", seg.url}, {"summary", seg.summary}}));
                break;
            case protocol::SegmentKind::Record:
                out.append(buildCqTag("record", {{"file", seg.fileId}, {"url", seg.url}}));
                break;
            case protocol::SegmentKind::Video:
                out.append(buildCqTag("video", {{"file", seg.fileId}, {"url", seg.url}}));
                break;
            case protocol::SegmentKind::File:
                out.append(buildCqTag("file", {{"file", seg.fileId}, {"name", seg.fileName}}));
                break;
            case protocol::SegmentKind::MarketFace:
                out.append(buildCqTag("mface", {{"summary", seg.summary}, {"emoji_id", seg.fileId}, {"key", seg.key}}));
                break;
            case protocol::SegmentKind::LightApp:
                out.append(buildCqTag("json", {{"data", seg.appPayload}}));
                break;
            case protocol::SegmentKind::Poke:
                out.append(buildCqTag(
                    "poke",
                    {{"type", std::to_string(seg.busiType)}, {"id", std::to_string(seg.subType)}}));
                break;
            default:
                out.append(escapeCqText(seg.text));
                break;
        }
    }
    return out;
}

}  // namespace deepsuki::qqnt::onebot11
