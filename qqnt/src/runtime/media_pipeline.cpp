#include "deepsuki/qqnt/runtime/media_pipeline.hpp"

#include "forward_images.hpp"

#include "deepsuki/qqnt/crypto/hash.hpp"
#include "deepsuki/qqnt/net/resource_loader.hpp"
#include "deepsuki/qqnt/onebot11/cq_codec.hpp"
#include "deepsuki/qqnt/protocol/group_operations.hpp"
#include "deepsuki/qqnt/protocol/long_msg.hpp"
#include "deepsuki/qqnt/protocol/message_codec.hpp"
#include "deepsuki/qqnt/protocol/rich_media.hpp"

#include <trantor/net/EventLoop.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <limits>

namespace deepsuki::qqnt::runtime {
namespace {

using protocol::RichMediaFile;
using protocol::RichMediaKind;

std::optional<std::uint64_t> forwardNodeUin(const nlohmann::json& item, const char* key) {
    const auto it = item.find(key);
    if (it == item.end() || it->is_null()) return std::nullopt;
    if (it->is_number_unsigned()) return it->get<std::uint64_t>();
    if (it->is_number_integer()) {
        const auto value = it->get<std::int64_t>();
        if (value >= 0) return static_cast<std::uint64_t>(value);
        return std::nullopt;
    }
    if (it->is_string()) {
        const auto& text = it->get_ref<const std::string&>();
        std::uint64_t value = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (!text.empty() && error == std::errc{} && end == text.data() + text.size()) return value;
    }
    return std::nullopt;
}

void sso(
    const std::shared_ptr<session::BotSession>& session,
    std::string command,
    std::vector<std::uint8_t> payload,
    std::function<void(std::expected<std::vector<std::uint8_t>, std::string>)> callback) {
    if (!session || !session->isOnline()) {
        callback(std::unexpected(std::string("BotSession is not online")));
        return;
    }
    msf::SsoRequestOptions opts;
    opts.command = std::move(command);
    opts.payload = std::move(payload);
    opts.protocol = codec::ServiceProtocol::Protocol12;
    opts.encrypt = codec::EncryptType::D2Key;
    opts.signIfWhitelisted = true;
    session->sendSsoRequest(
        std::move(opts),
        [callback = std::move(callback)](std::expected<codec::SsoResponse, msf::SsoError> resp) {
            if (!resp.has_value()) {
                callback(std::unexpected(resp.error().message));
                return;
            }
            if (resp->retcode != 0) {
                callback(std::unexpected(
                    "SSO retcode " + std::to_string(resp->retcode) +
                    (resp->extra.empty() ? "" : ": " + resp->extra)));
                return;
            }
            callback(std::move(resp->payload));
        });
}

std::string fileNameOf(std::string_view ref) {
    const auto slash = ref.find_last_of("/\\");
    std::string name = slash == std::string_view::npos ? std::string(ref) : std::string(ref.substr(slash + 1));
    const auto q = name.find('?');
    if (q != std::string::npos) {
        name.erase(q);
    }
    return name.empty() ? "file.bin" : name;
}

std::span<const std::uint8_t> first10m(const std::vector<std::uint8_t>& bytes) {
    return std::span<const std::uint8_t>(bytes.data(), std::min<std::size_t>(bytes.size(), 10U * 1024U * 1024U));
}

void withHighwaySession(
    const std::shared_ptr<session::BotSession>& session,
    std::function<void(std::expected<protocol::HighwaySessionResult, std::string>)> callback) {
    session->sendHighwaySessionRequest(
        [session, callback = std::move(callback)](std::expected<codec::SsoResponse, msf::SsoError> resp) {
            if (!resp.has_value()) {
                callback(std::unexpected(resp.error().message));
                return;
            }
            if (resp->retcode != 0) {
                callback(std::unexpected("HttpConn.0x6ff_501 retcode " + std::to_string(resp->retcode)));
                return;
            }
            callback(protocol::parseHighwaySessionResp(resp->payload, session->uin()));
        });
}

std::string highwayUrl(const protocol::HighwaySessionResult& session, const std::vector<std::string>& fallback) {
    if (const auto it = session.serversByServiceType.find(1); it != session.serversByServiceType.end() && !it->second.empty()) {
        return it->second.front();
    }
    return fallback.empty() ? std::string() : fallback.front();
}

void putHighway(
    const std::shared_ptr<session::BotSession>& session,
    const protocol::HighwaySessionResult& ticket,
    std::uint32_t commandId,
    std::vector<std::uint8_t> ext,
    std::vector<std::uint8_t> file,
    const std::vector<std::string>& fallbackUrls,
    std::function<void(std::expected<void, std::string>)> callback) {
    const auto url = highwayUrl(ticket, fallbackUrls);
    if (url.empty()) {
        callback(std::unexpected(std::string("Highway session did not include an upload server")));
        return;
    }
    session::BotSession::HighwayUploadRequest req;
    req.url = url;
    req.commandId = commandId;
    req.serviceTicket = ticket.sigSession;
    req.extendInfo = std::move(ext);
    req.file = std::move(file);
    session->uploadHighway(std::move(req), std::move(callback));
}

void uploadRich(
    const std::shared_ptr<session::BotSession>& session,
    bool isGroup,
    std::uint64_t peerUin,
    const std::string& peerUid,
    protocol::MessageSegment& segment,
    std::function<void(std::expected<void, std::string>)> callback) {
    const auto kind = segment.kind == protocol::SegmentKind::Record
                          ? RichMediaKind::Record
                          : (segment.kind == protocol::SegmentKind::Video ? RichMediaKind::Video : RichMediaKind::Image);
    const std::string ref = !segment.fileId.empty() ? segment.fileId : segment.url;
    net::loadResource(session->eventLoop(), ref, [=, &segment, callback = std::move(callback)](auto loaded) mutable {
        if (!loaded.has_value()) {
            callback(std::unexpected(loaded.error()));
            return;
        }
        std::expected<RichMediaFile, std::string> main = std::unexpected(std::string("unsupported media"));
        std::optional<RichMediaFile> thumb;
        if (kind == RichMediaKind::Image) {
            auto probed = protocol::probeImage(*loaded);
            if (!probed.has_value()) {
                callback(std::unexpected(probed.error()));
                return;
            }
            main = protocol::describeImage(std::move(*loaded), fileNameOf(ref));
        } else if (kind == RichMediaKind::Record) {
            main = protocol::describeRecord(std::move(*loaded), fileNameOf(ref));
            if (!main.has_value()) {
                callback(std::unexpected(main.error()));
                return;
            }
        } else {
            main = protocol::describeVideo(std::move(*loaded), fileNameOf(ref), segment.duration);
            if (!segment.coverRef.empty()) {
                // Cover is resolved below before the OIDB request.
            } else {
                const std::uint8_t jpeg[] = {0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x0B, 0x08, 0x00, 0x01,
                                             0x00, 0x01, 0x01, 0x01, 0x11, 0x00, 0xFF, 0xD9};
                thumb = protocol::describeImage(std::vector<std::uint8_t>(std::begin(jpeg), std::end(jpeg)), "cover.jpg");
            }
        }
        if (!main.has_value()) {
            callback(std::unexpected(main.error()));
            return;
        }
        auto onError = callback;
        auto sendUpload = [=, &segment, callback = std::move(callback)](std::optional<RichMediaFile> cover) mutable {
            const auto random = static_cast<std::uint64_t>(segment.fileSize ^ main->bytes.size() ^ peerUin);
            auto payload = protocol::buildRichUploadOidb(
                kind, isGroup, isGroup ? peerUin : 0, peerUid, *main, cover ? &*cover : nullptr,
                segment.subType, segment.summary, random == 0 ? 1 : random);
            sso(session, protocol::oidbTrpcCommand(protocol::richUploadCommand(kind, isGroup), 100), std::move(payload),
                [=, &segment, callback = std::move(callback)](auto body) mutable {
                    if (!body.has_value()) {
                        callback(std::unexpected(body.error()));
                        return;
                    }
                    auto parsed = protocol::parseRichUploadOidb(*body);
                    if (!parsed.has_value()) {
                        callback(std::unexpected(parsed.error()));
                        return;
                    }
                    if (parsed->uKey.empty()) {
                        segment.preparedElems = protocol::buildNtv2MessageElems(isGroup, kind, parsed->compatInner, parsed->msgInfo);
                        segment.fileId = parsed->fileUuid;
                        callback({});
                        return;
                    }
                    withHighwaySession(session, [=, &segment, callback = std::move(callback), parsed = std::move(*parsed)](auto ticket) mutable {
                        if (!ticket.has_value()) {
                            callback(std::unexpected(ticket.error()));
                            return;
                        }
                        auto ext = protocol::buildNtv2HighwayExt(
                            parsed.fileUuid, parsed.uKey, parsed.fileSha1Hex, parsed.httpUrls, parsed.msgInfo);
                        putHighway(session, *ticket, protocol::richHighwayCommandId(kind, isGroup, false), std::move(ext),
                                   main->bytes, parsed.httpUrls,
                                   [=, &segment, callback = std::move(callback)](auto put) mutable {
                                       if (!put.has_value()) {
                                           callback(std::unexpected(put.error()));
                                           return;
                                       }
                                       segment.preparedElems = protocol::buildNtv2MessageElems(
                                           isGroup, kind, parsed.compatInner, parsed.msgInfo);
                                       segment.fileId = parsed.fileUuid;
                                       callback({});
                                   });
                    });
                });
        };
        if (kind == RichMediaKind::Video && !segment.coverRef.empty()) {
            net::loadResource(session->eventLoop(), segment.coverRef, [onError, sendUpload = std::move(sendUpload)](auto coverBytes) mutable {
                if (!coverBytes.has_value()) {
                    onError(std::unexpected(coverBytes.error()));
                    return;
                }
                auto probed = protocol::probeImage(*coverBytes);
                if (!probed.has_value()) {
                    onError(std::unexpected(probed.error()));
                    return;
                }
                sendUpload(protocol::describeImage(std::move(*coverBytes), "cover.jpg"));
            });
            return;
        }
        sendUpload(std::move(thumb));
    });
}

} // namespace

void uploadGroupFileBytes(
    const std::shared_ptr<session::BotSession>& session,
    std::uint64_t groupUin,
    std::string folderId,
    std::string fileName,
    std::vector<std::uint8_t> bytes,
    std::function<void(std::expected<std::string, std::string>)> callback) {
    const auto md5 = crypto::md5(bytes);
    const auto sha = crypto::sha1(bytes);
    const auto tri = crypto::triSha1(bytes);
    const auto md510 = crypto::md5(first10m(bytes));
    auto payload = protocol::buildGroupFileUploadOidb(groupUin, folderId, fileName, bytes.size(), sha, tri, md5);
    sso(session, "OidbSvcTrpcTcp.0x6d6_0", std::move(payload),
        [=, bytes = std::move(bytes), callback = std::move(callback)](auto body) mutable {
            if (!body.has_value()) {
                callback(std::unexpected(body.error()));
                return;
            }
            auto ticket = protocol::parseGroupFileUploadOidb(*body);
            if (!ticket.has_value()) {
                callback(std::unexpected(ticket.error()));
                return;
            }
            const std::string fileId = ticket->fileId;
            auto feed = [session, groupUin, fileId, callback]() {
                const std::uint32_t random = 1;
                sso(session, "OidbSvcTrpcTcp.0x6d9_4", protocol::buildGroupFileFeedOidb(groupUin, fileId, random),
                    [callback = std::move(callback), fileId](auto feedBody) {
                        if (!feedBody.has_value()) {
                            callback(std::unexpected(feedBody.error()));
                            return;
                        }
                        auto ack = protocol::parseGroupFsAck(*feedBody, 5, "OidbSvcTrpcTcp.0x6d9_4");
                        if (!ack.has_value()) {
                            callback(std::unexpected(ack.error()));
                            return;
                        }
                        callback(fileId);
                    });
            };
            if (ticket->exists) {
                feed();
                return;
            }
            withHighwaySession(session, [session, groupUin, fileName, bytes = std::move(bytes), md5, md510, tri, ticket = std::move(*ticket), callback, feed = std::move(feed)](auto hw) mutable {
                if (!hw.has_value()) {
                    callback(std::unexpected(hw.error()));
                    return;
                }
                const std::string host = ticket.uploadIp.empty() && !hw->serversByServiceType.empty()
                                             ? std::string()
                                             : ticket.uploadIp;
                auto ext = protocol::buildFileUploadExt(
                    session->uin(), groupUin, fileName, bytes.size(), md5, ticket.fileKey, md510, tri, ticket.fileId,
                    ticket.checkKey, host, ticket.uploadPort == 0 ? 80 : ticket.uploadPort, true);
                std::vector<std::string> fallback;
                if (!ticket.uploadIp.empty()) {
                    fallback.push_back("http://" + ticket.uploadIp + ":" + std::to_string(ticket.uploadPort == 0 ? 80 : ticket.uploadPort) + "/");
                }
                putHighway(session, *hw, 71, std::move(ext), std::move(bytes), fallback,
                           [feed = std::move(feed), callback = std::move(callback)](auto put) mutable {
                               if (!put.has_value()) {
                                   callback(std::unexpected(put.error()));
                                   return;
                               }
                               feed();
                           });
            });
        });
}

void uploadPrivateFileBytes(
    const std::shared_ptr<session::BotSession>& session,
    std::uint64_t peerUin,
    std::string peerUid,
    std::string fileName,
    std::vector<std::uint8_t> bytes,
    std::function<void(std::expected<protocol::SendMessageResult, std::string>)> callback) {
    if (bytes.size() > 0xffffffffULL) {
        callback(std::unexpected(std::string("private file exceeds 4 GiB")));
        return;
    }
    const auto md5 = crypto::md5(bytes);
    const auto sha = crypto::sha1(bytes);
    const auto tri = crypto::triSha1(bytes);
    const auto md510 = crypto::md5(first10m(bytes));
    auto payload = protocol::buildOfflineFileUploadOidb(
        session->uid(), peerUid, fileName, static_cast<std::uint32_t>(bytes.size()), md5, md510, sha, tri);
    sso(session, "OidbSvcTrpcTcp.0xe37_1700", std::move(payload),
        [=, bytes = std::move(bytes), callback = std::move(callback)](auto body) mutable {
            if (!body.has_value()) {
                callback(std::unexpected(body.error()));
                return;
            }
            auto ticket = protocol::parseOfflineFileUploadOidb(*body);
            if (!ticket.has_value()) {
                callback(std::unexpected(ticket.error()));
                return;
            }
            const auto fileUuid = ticket->uuid;
            const auto crcMedia = ticket->crcMedia;
            const auto fileSize = bytes.size();
            auto sendMsg = [session, peerUin, peerUid, fileName, md510, fileUuid, crcMedia, fileSize, callback]() {
                const auto now = static_cast<std::uint32_t>(std::time(nullptr));
                auto msg = protocol::buildPrivateFileMessage(
                    peerUin, peerUid, fileName, fileUuid, crcMedia, md510, fileSize, 1, now, now + 7 * 24 * 3600);
                sso(session, "MessageSvc.PbSendMsg", std::move(msg), [callback](auto sent) {
                    if (!sent.has_value()) {
                        callback(std::unexpected(sent.error()));
                        return;
                    }
                    callback(protocol::parseSendMsgResponse(*sent));
                });
            };
            if (ticket->exists) {
                sendMsg();
                return;
            }
            withHighwaySession(session, [session, fileName, bytes = std::move(bytes), md5, sha, md510, tri, ticket = std::move(*ticket), callback, sendMsg](auto hw) mutable {
                if (!hw.has_value()) {
                    callback(std::unexpected(hw.error()));
                    return;
                }
                std::string host;
                std::uint32_t port = 80;
                if (!ticket.uploadUrls.empty()) {
                    auto url = ticket.uploadUrls.front();
                    if (url.rfind("http://", 0) == 0) url.erase(0, 7);
                    const auto colon = url.rfind(':');
                    if (colon != std::string::npos) {
                        host = url.substr(0, colon);
                        try {
                            port = static_cast<std::uint32_t>(std::stoul(url.substr(colon + 1)));
                        } catch (...) {
                            port = 80;
                        }
                    }
                }
                auto ext = protocol::buildFileUploadExt(
                    session->uin(), 0, fileName, bytes.size(), md5, sha, md510, tri, ticket.uuid, ticket.uploadKey, host, port, false);
                putHighway(session, *hw, 95, std::move(ext), std::move(bytes), ticket.uploadUrls,
                           [sendMsg, callback](auto put) {
                               if (!put.has_value()) {
                                   callback(std::unexpected(put.error()));
                                   return;
                               }
                               sendMsg();
                           });
            });
        });
}

void detail::prepareForwardImages(
    std::vector<protocol::ForwardNode> nodes,
    std::vector<std::size_t> inlineNodes,
    ForwardImageUploader upload,
    std::function<void(std::expected<std::vector<protocol::ForwardNode>, std::string>)> callback) {
    auto state = std::make_shared<std::vector<protocol::ForwardNode>>(std::move(nodes));
    std::vector<protocol::MessageSegment*> pending;
    for (const auto index : inlineNodes) {
        for (auto& part : (*state)[index].content) {
            if (part.kind == protocol::SegmentKind::Image && part.preparedElems.empty() && part.rawElem.empty()) {
                pending.push_back(&part);
            }
        }
    }

    auto step = std::make_shared<std::function<void()>>();
    const std::weak_ptr<std::function<void()>> weakStep = step;
    *step = [state, pending = std::move(pending), upload = std::move(upload),
             callback = std::move(callback), weakStep, index = std::size_t{0}]() mutable {
        if (index == pending.size()) {
            callback(std::move(*state));
            return;
        }
        auto* part = pending[index++];
        // Keep the node storage alive until this upload's callback runs.
        upload(*part, [step = weakStep.lock(), part, callback](ForwardImageResult result) {
            if (!result.has_value()) {
                callback(std::unexpected("forward image preparation failed: " + result.error()));
            } else if (part->preparedElems.empty()) {
                callback(std::unexpected(std::string("forward image upload returned no message elements")));
            } else {
                (*step)();
            }
        });
    };
    (*step)();
}

void prepareOutboundSegments(
    const std::shared_ptr<session::BotSession>& session,
    protocol::ChatType chatType,
    std::uint64_t peerUin,
    std::string peerUid,
    std::vector<protocol::MessageSegment> segments,
    std::function<std::optional<CachedOutboundMessage>(std::int64_t)> lookup,
    std::function<void(std::expected<PreparedOutbound, std::string>)> callback) {
    auto state = std::make_shared<PreparedOutbound>();
    state->segments = std::move(segments);
    auto index = std::make_shared<std::size_t>(0);
    auto step = std::make_shared<std::function<void()>>();
    const std::weak_ptr<std::function<void()>> weakStep = step;
    *step = [=]() mutable {
        if (*index >= state->segments.size()) {
            callback(*state);
            return;
        }
        auto& seg = state->segments[*index];
        auto next = [index, step = weakStep.lock()] {
            if (!step) return;
            ++(*index);
            (*step)();
        };
        if (seg.kind == protocol::SegmentKind::Dice || seg.kind == protocol::SegmentKind::Rps) {
            callback(std::unexpected(
                std::string("native dice/rps element encoding is not verified")));
            return;
        }
        if (seg.kind == protocol::SegmentKind::Image || seg.kind == protocol::SegmentKind::Record ||
            seg.kind == protocol::SegmentKind::Video) {
            if (!seg.preparedElems.empty()) {
                next();
                return;
            }
            uploadRich(session, chatType == protocol::ChatType::Group, peerUin, peerUid, seg,
                       [=](auto done) {
                           if (!done.has_value()) {
                               callback(std::unexpected(done.error()));
                               return;
                           }
                           next();
                       });
            return;
        }
        if (seg.kind == protocol::SegmentKind::File) {
            const std::string ref = !seg.fileId.empty() ? seg.fileId : seg.url;
            net::loadResource(session->eventLoop(), ref, [=, &seg](auto bytes) mutable {
                if (!bytes.has_value()) {
                    callback(std::unexpected(bytes.error()));
                    return;
                }
                const std::string name = seg.fileName.empty() ? fileNameOf(ref) : seg.fileName;
                if (chatType == protocol::ChatType::Group) {
                    uploadGroupFileBytes(session, peerUin, "/", name, std::move(*bytes), [=, &seg](auto id) mutable {
                        if (!id.has_value()) {
                            callback(std::unexpected(id.error()));
                            return;
                        }
                        seg.fileId = *id;
                        seg.fileName = name;
                        protocol::SendMessageResult sent;
                        sent.result = 0;
                        state->alreadySent = sent;
                        next();
                    });
                } else {
                    uploadPrivateFileBytes(session, peerUin, peerUid, name, std::move(*bytes), [=](auto sent) {
                        if (!sent.has_value()) {
                            callback(std::unexpected(sent.error()));
                            return;
                        }
                        state->alreadySent = *sent;
                        next();
                    });
                }
            });
            return;
        }
        if (seg.kind == protocol::SegmentKind::Forward && seg.preparedElems.empty()) {
            if (!seg.fileId.empty()) {
                std::vector<std::string> preview = {seg.summary.empty() ? "[聊天记录]" : seg.summary};
                auto elem = protocol::buildForwardRichMsgElem(seg.fileId, preview);
                if (elem.empty()) {
                    callback(std::unexpected(std::string("could not build forward card")));
                    return;
                }
                seg.preparedElems = {std::move(elem)};
                next();
                return;
            }
            std::vector<protocol::ForwardNode> nodes;
            std::vector<std::size_t> inlineNodes;
            if (!seg.appPayload.empty()) {
                auto json = nlohmann::json::parse(seg.appPayload, nullptr, false);
                if (!json.is_array()) {
                    callback(std::unexpected(std::string("forward payload is not a node array")));
                    return;
                }
                for (const auto& item : json) {
                    if (!item.is_object()) {
                        callback(std::unexpected(std::string("forward node must be an object")));
                        return;
                    }
                    protocol::ForwardNode node;
                    const auto userId = forwardNodeUin(item, "user_id");
                    const auto uin = forwardNodeUin(item, "uin");
                    if ((item.contains("user_id") && !item["user_id"].is_null() && !userId) ||
                        (item.contains("uin") && !item["uin"].is_null() && !uin)) {
                        callback(std::unexpected(std::string("invalid forward node user id")));
                        return;
                    }
                    node.uin = userId.value_or(uin.value_or(0));
                    if (item.contains("nickname") && item["nickname"].is_string()) node.name = item["nickname"].get<std::string>();
                    else if (item.contains("name") && item["name"].is_string()) node.name = item["name"].get<std::string>();
                    if (item.contains("uid") && item["uid"].is_string()) node.uid = item["uid"].get<std::string>();
                    if (node.uid.empty() && node.uin == session->uin()) node.uid = session->uid();
                    if (const auto time = forwardNodeUin(item, "time")) node.time = *time;
                    if (item.contains("id")) {
                        const auto id = forwardNodeUin(item, "id");
                        if (!id || *id > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                            callback(std::unexpected(std::string("invalid forward message id")));
                            return;
                        }
                        if (lookup) {
                            if (auto found = lookup(static_cast<std::int64_t>(*id)); found.has_value()) {
                                node.uin = found->senderUin;
                                node.uid = found->senderUid;
                                if (node.name.empty()) node.name = found->senderName;
                                node.time = found->time;
                                node.content = found->segments;
                            }
                        }
                    }
                    if (item.contains("content")) {
                        auto parsed = onebot11::parseMessageJson(item.at("content"), false);
                        if (!parsed.has_value()) {
                            callback(std::unexpected(parsed.error()));
                            return;
                        }
                        if (node.content.empty()) {
                            node.content = std::move(*parsed);
                            inlineNodes.push_back(nodes.size());
                        }
                    }
                    if (node.name.empty()) node.name = std::to_string(node.uin);
                    nodes.push_back(std::move(node));
                }
            }
            if (nodes.empty()) {
                callback(std::unexpected(std::string("forward message has no nodes")));
                return;
            }
            detail::prepareForwardImages(
                std::move(nodes), std::move(inlineNodes),
                [session, chatType, peerUin, peerUid](auto& part, auto done) {
                    uploadRich(session, chatType == protocol::ChatType::Group, peerUin, peerUid, part, std::move(done));
                },
                [=, &seg](auto prepared) {
                    if (!prepared.has_value()) {
                        callback(std::unexpected(prepared.error()));
                        return;
                    }
                    const bool isGroup = chatType == protocol::ChatType::Group;
                    const std::uint32_t platform = session->clientProfile().osName == "Linux" ? 6U : 3U;
                    auto payload = protocol::buildLongMsgSendRequest(
                        isGroup, peerUid, isGroup ? peerUin : 0, *prepared, platform);
                    std::vector<std::string> previews;
                    for (const auto& node : *prepared) {
                        std::string line = node.name + ": ";
                        for (const auto& part : node.content) {
                            if (part.kind == protocol::SegmentKind::Text) line += part.text;
                        }
                        previews.push_back(std::move(line));
                    }
                    sso(session, "trpc.group.long_msg_interface.MsgService.SsoSendLongMsg", std::move(payload),
                        [=, &seg, previews = std::move(previews)](auto body) {
                            if (!body.has_value()) {
                                callback(std::unexpected(body.error()));
                                return;
                            }
                            auto resId = protocol::parseLongMsgSendResponse(*body);
                            if (!resId.has_value()) {
                                callback(std::unexpected(resId.error()));
                                return;
                            }
                            auto elem = protocol::buildForwardRichMsgElem(*resId, previews);
                            if (elem.empty()) {
                                callback(std::unexpected(std::string("could not build forward card")));
                                return;
                            }
                            seg.fileId = *resId;
                            seg.preparedElems = {std::move(elem)};
                            next();
                        });
                });
            return;
        }
        next();
    };
    (*step)();
}

} // namespace deepsuki::qqnt::runtime
