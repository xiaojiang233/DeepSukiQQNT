#include "deepsuki/qqnt/protocol/group_fs.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"

#include <string>

namespace deepsuki::qqnt::protocol {
namespace {

using codec::ProtoReader;
using codec::ProtoWriter;

constexpr std::uint32_t kAppId = 7;
constexpr std::uint32_t kBusId = 102;

template <typename Fn>
void eachField(std::span<const std::uint8_t> data, Fn&& fn) {
    ProtoReader reader(data);
    std::uint32_t field = 0;
    std::uint32_t wt = 0;
    while (!reader.done() && reader.nextField(field, wt)) {
        fn(reader, field, wt);
    }
}

std::expected<std::vector<std::uint8_t>, std::string> oidbBody(
    std::span<const std::uint8_t> payload,
    std::string_view label) {
    auto oidb = decodeOidb(payload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(std::string(label) + " failed with result " + std::to_string(oidb->result) +
                               (oidb->message.empty() ? "" : ": " + oidb->message));
    }
    return std::move(oidb->body);
}

struct Ack {
    std::int64_t code{0};
    std::string message;
};

Ack readAck(std::span<const std::uint8_t> body) {
    Ack ack;
    eachField(body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 1 && wt == 0) {
            std::int32_t code = 0;
            if (reader.readI32(code)) {
                ack.code = code;
            }
        } else if (field == 2 && wt == 2) {
            (void)reader.readString(ack.message);
        } else {
            (void)reader.skipField(wt);
        }
    });
    return ack;
}

std::string ipv4FromQq(std::uint32_t raw) {
    return std::to_string(raw & 0xffU) + "." + std::to_string((raw >> 8) & 0xffU) + "." +
           std::to_string((raw >> 16) & 0xffU) + "." + std::to_string((raw >> 24) & 0xffU);
}

GroupFsEntry readFile(std::span<const std::uint8_t> body) {
    GroupFsEntry entry;
    eachField(body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 1 && wt == 2) (void)reader.readString(entry.id);
        else if (field == 2 && wt == 2) (void)reader.readString(entry.name);
        else if (field == 3 && wt == 0) (void)reader.readU64(entry.size);
        else if (field == 4 && wt == 0) (void)reader.readU32(entry.busId);
        else if (field == 6 && wt == 0) (void)reader.readU32(entry.uploadTime);
        else if (field == 8 && wt == 0) (void)reader.readU32(entry.modifyTime);
        else if (field == 9 && wt == 0) (void)reader.readU32(entry.downloadTimes);
        else if (field == 15 && wt == 0) (void)reader.readU64(entry.uploaderUin);
        else if (field == 16 && wt == 2) (void)reader.readString(entry.parentId);
        else (void)reader.skipField(wt);
    });
    return entry;
}

GroupFsEntry readFolder(std::span<const std::uint8_t> body) {
    GroupFsEntry entry;
    entry.folder = true;
    eachField(body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 1 && wt == 2) (void)reader.readString(entry.id);
        else if (field == 2 && wt == 2) (void)reader.readString(entry.parentId);
        else if (field == 3 && wt == 2) (void)reader.readString(entry.name);
        else if (field == 4 && wt == 0) (void)reader.readU32(entry.uploadTime);
        else if (field == 5 && wt == 0) (void)reader.readU32(entry.modifyTime);
        else if (field == 6 && wt == 0) (void)reader.readU64(entry.uploaderUin);
        else (void)reader.skipField(wt);
    });
    return entry;
}

} // namespace

std::vector<std::uint8_t> buildGroupFileUploadOidb(
    std::uint64_t groupUin,
    std::string_view folderId,
    std::string_view fileName,
    std::uint64_t fileSize,
    std::span<const std::uint8_t> sha1,
    std::span<const std::uint8_t> triSha1Bytes,
    std::span<const std::uint8_t> md5) {
    ProtoWriter body;
    body.nestedField(
        1,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
            req.varintField(3, kBusId);
            req.varintField(4, 6);
            req.stringField(5, folderId.empty() ? "/" : folderId);
            req.stringField(6, fileName);
            req.stringField(7, std::string("/") + std::string(fileName));
            req.varintField(8, fileSize);
            req.bytesField(9, sha1);
            req.bytesField(10, triSha1Bytes);
            req.bytesField(11, md5);
        },
        true);
    return encodeOidb(0x6d6, 0, body.data());
}

std::expected<GroupFsUploadTicket, std::string> parseGroupFileUploadOidb(std::span<const std::uint8_t> payload) {
    auto body = oidbBody(payload, "OidbSvcTrpcTcp.0x6d6_0");
    if (!body.has_value()) {
        return std::unexpected(body.error());
    }
    std::span<const std::uint8_t> upload;
    eachField(*body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 1 && wt == 2) (void)reader.readBytes(upload);
        else (void)reader.skipField(wt);
    });
    GroupFsUploadTicket out;
    auto ack = readAck(upload);
    if (ack.code != 0) {
        return std::unexpected("group file upload rejected (" + std::to_string(ack.code) + "): " + ack.message);
    }
    eachField(upload, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 4 && wt == 2) (void)reader.readString(out.uploadIp);
        else if (field == 7 && wt == 2) (void)reader.readString(out.fileId);
        else if (field == 8 && wt == 2) (void)reader.readBytesVec(out.fileKey);
        else if (field == 9 && wt == 2) (void)reader.readBytesVec(out.checkKey);
        else if (field == 10 && wt == 0) {
            bool exists = false;
            if (reader.readBool(exists)) out.exists = exists;
        } else if (field == 14 && wt == 0) (void)reader.readU32(out.uploadPort);
        else (void)reader.skipField(wt);
    });
    return out;
}

std::vector<std::uint8_t> buildGroupFileDownloadOidb(std::uint64_t groupUin, std::string_view fileId) {
    ProtoWriter body;
    body.nestedField(
        3,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
            req.varintField(3, kBusId);
            req.stringField(4, fileId);
        },
        true);
    return encodeOidb(0x6d6, 2, body.data());
}

std::expected<std::string, std::string> parseGroupFileDownloadOidb(
    std::span<const std::uint8_t> payload,
    std::string_view fileName) {
    auto body = oidbBody(payload, "OidbSvcTrpcTcp.0x6d6_2");
    if (!body.has_value()) return std::unexpected(body.error());
    std::span<const std::uint8_t> download;
    eachField(*body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 3 && wt == 2) (void)reader.readBytes(download);
        else (void)reader.skipField(wt);
    });
    auto ack = readAck(download);
    if (ack.code != 0) {
        return std::unexpected("group file download rejected (" + std::to_string(ack.code) + "): " + ack.message);
    }
    std::string dns;
    std::string httpsDns;
    std::vector<std::uint8_t> urlBytes;
    eachField(download, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 5 && wt == 2) (void)reader.readString(dns);
        else if (field == 6 && wt == 2) (void)reader.readBytesVec(urlBytes);
        else if (field == 13 && wt == 2) (void)reader.readString(httpsDns);
        else (void)reader.skipField(wt);
    });
    const std::string host = !httpsDns.empty() ? httpsDns : dns;
    if (host.empty() || urlBytes.empty()) {
        return std::unexpected(std::string("group file download response has no URL"));
    }
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string hex(urlBytes.size() * 2, '0');
    for (std::size_t i = 0; i < urlBytes.size(); ++i) {
        hex[i * 2] = kHex[urlBytes[i] >> 4];
        hex[i * 2 + 1] = kHex[urlBytes[i] & 0x0f];
    }
    return "https://" + host + "/ftn_handler/" + hex + "/?fname=" + std::string(fileName);
}

std::vector<std::uint8_t> buildGroupFileDeleteOidb(std::uint64_t groupUin, std::string_view fileId) {
    ProtoWriter body;
    body.nestedField(
        4,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
            req.varintField(3, kBusId);
            req.stringField(5, fileId);
        },
        true);
    return encodeOidb(0x6d6, 3, body.data());
}

std::vector<std::uint8_t> buildGroupFileMoveOidb(
    std::uint64_t groupUin,
    std::string_view fileId,
    std::string_view parentFolderId,
    std::string_view destFolderId) {
    ProtoWriter body;
    body.nestedField(
        6,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
            req.varintField(3, kBusId);
            req.stringField(4, fileId);
            req.stringField(5, parentFolderId);
            req.stringField(6, destFolderId);
        },
        true);
    return encodeOidb(0x6d6, 5, body.data());
}

std::vector<std::uint8_t> buildGroupFolderCreateOidb(
    std::uint64_t groupUin,
    std::string_view parentFolderId,
    std::string_view name) {
    ProtoWriter body;
    body.nestedField(
        1,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
            req.stringField(3, parentFolderId.empty() ? "/" : parentFolderId);
            req.stringField(4, name);
        },
        true);
    return encodeOidb(0x6d7, 0, body.data());
}

std::vector<std::uint8_t> buildGroupFolderDeleteOidb(std::uint64_t groupUin, std::string_view folderId) {
    ProtoWriter body;
    body.nestedField(
        2,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
            req.stringField(3, folderId);
        },
        true);
    return encodeOidb(0x6d7, 1, body.data());
}

std::vector<std::uint8_t> buildGroupFolderRenameOidb(
    std::uint64_t groupUin,
    std::string_view folderId,
    std::string_view newName) {
    ProtoWriter body;
    body.nestedField(
        3,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
            req.stringField(3, folderId);
            req.stringField(4, newName);
        },
        true);
    return encodeOidb(0x6d7, 2, body.data());
}

std::expected<void, std::string> parseGroupFsAck(
    std::span<const std::uint8_t> payload,
    std::uint32_t responseField,
    std::string_view label) {
    auto body = oidbBody(payload, label);
    if (!body.has_value()) return std::unexpected(body.error());
    std::span<const std::uint8_t> inner;
    eachField(*body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == responseField && wt == 2) (void)reader.readBytes(inner);
        else (void)reader.skipField(wt);
    });
    auto ack = readAck(inner);
    if (ack.code != 0) {
        return std::unexpected(std::string(label) + " rejected (" + std::to_string(ack.code) + "): " + ack.message);
    }
    return {};
}

std::vector<std::uint8_t> buildGroupFileListOidb(
    std::uint64_t groupUin,
    std::string_view folderId,
    std::uint32_t startIndex,
    std::uint32_t count) {
    ProtoWriter body;
    body.nestedField(
        2,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
            req.stringField(3, folderId.empty() ? "/" : folderId);
            req.varintField(5, count == 0 ? 50U : count);
            req.varintField(9, 1);
            req.varintField(13, startIndex);
            req.varintField(17, 2);
        },
        true);
    return encodeOidb(0x6d8, 1, body.data(), 1);
}

std::expected<GroupFsList, std::string> parseGroupFileListOidb(std::span<const std::uint8_t> payload) {
    auto body = oidbBody(payload, "OidbSvcTrpcTcp.0x6d8_1");
    if (!body.has_value()) return std::unexpected(body.error());
    std::span<const std::uint8_t> list;
    eachField(*body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 2 && wt == 2) (void)reader.readBytes(list);
        else (void)reader.skipField(wt);
    });
    auto ack = readAck(list);
    if (ack.code != 0) {
        return std::unexpected("group file list rejected (" + std::to_string(ack.code) + "): " + ack.message);
    }
    GroupFsList out;
    eachField(list, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 4 && wt == 0) {
            bool end = false;
            if (reader.readBool(end)) out.end = end;
        } else if (field == 5 && wt == 2) {
            std::span<const std::uint8_t> item;
            if (!reader.readBytes(item)) return;
            std::uint32_t type = 0;
            std::span<const std::uint8_t> folder;
            std::span<const std::uint8_t> file;
            eachField(item, [&](ProtoReader& ir, std::uint32_t f, std::uint32_t w) {
                if (f == 1 && w == 0) (void)ir.readU32(type);
                else if (f == 2 && w == 2) (void)ir.readBytes(folder);
                else if (f == 3 && w == 2) (void)ir.readBytes(file);
                else (void)ir.skipField(w);
            });
            if (type == 2) out.folders.push_back(readFolder(folder));
            else if (type == 1) out.files.push_back(readFile(file));
        } else {
            (void)reader.skipField(wt);
        }
    });
    return out;
}

std::vector<std::uint8_t> buildGroupFileCountOidb(std::uint64_t groupUin) {
    ProtoWriter body;
    body.nestedField(
        3,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
            req.varintField(3, 6);
        },
        true);
    return encodeOidb(0x6d8, 2, body.data(), 1);
}

std::expected<GroupFsCount, std::string> parseGroupFileCountOidb(std::span<const std::uint8_t> payload) {
    auto body = oidbBody(payload, "OidbSvcTrpcTcp.0x6d8_2");
    if (!body.has_value()) return std::unexpected(body.error());
    std::span<const std::uint8_t> count;
    eachField(*body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 3 && wt == 2) (void)reader.readBytes(count);
        else (void)reader.skipField(wt);
    });
    auto ack = readAck(count);
    if (ack.code != 0) return std::unexpected(ack.message);
    GroupFsCount out;
    eachField(count, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 4 && wt == 0) (void)reader.readU32(out.fileCount);
        else if (field == 6 && wt == 0) (void)reader.readU32(out.limitCount);
        else if (field == 7 && wt == 0) {
            bool full = false;
            if (reader.readBool(full)) out.full = full;
        } else (void)reader.skipField(wt);
    });
    return out;
}

std::vector<std::uint8_t> buildGroupFileSpaceOidb(std::uint64_t groupUin) {
    ProtoWriter body;
    body.nestedField(
        4,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, kAppId);
        },
        true);
    return encodeOidb(0x6d8, 3, body.data(), 1);
}

std::expected<GroupFsSpace, std::string> parseGroupFileSpaceOidb(std::span<const std::uint8_t> payload) {
    auto body = oidbBody(payload, "OidbSvcTrpcTcp.0x6d8_3");
    if (!body.has_value()) return std::unexpected(body.error());
    std::span<const std::uint8_t> space;
    eachField(*body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 4 && wt == 2) (void)reader.readBytes(space);
        else (void)reader.skipField(wt);
    });
    auto ack = readAck(space);
    if (ack.code != 0) return std::unexpected(ack.message);
    GroupFsSpace out;
    eachField(space, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 4 && wt == 0) (void)reader.readU64(out.totalSpace);
        else if (field == 5 && wt == 0) (void)reader.readU64(out.usedSpace);
        else (void)reader.skipField(wt);
    });
    return out;
}

std::vector<std::uint8_t> buildGroupFileFeedOidb(
    std::uint64_t groupUin,
    std::string_view fileId,
    std::uint32_t random) {
    ProtoWriter body;
    body.nestedField(
        5,
        [&](ProtoWriter& req) {
            req.varintField(1, groupUin);
            req.varintField(2, 2);
            req.nestedField(
                3,
                [&](ProtoWriter& info) {
                    info.varintField(1, kBusId);
                    info.stringField(2, fileId);
                    info.varintField(3, random);
                    info.varintField(5, 1);
                },
                true);
        },
        true);
    return encodeOidb(0x6d9, 4, body.data());
}

std::vector<std::uint8_t> buildFileUploadExt(
    std::uint64_t senderUin,
    std::uint64_t groupUin,
    std::string_view fileName,
    std::uint64_t fileSize,
    std::span<const std::uint8_t> md5,
    std::span<const std::uint8_t> checkKey,
    std::span<const std::uint8_t> md5_10m,
    std::span<const std::uint8_t> triSha1Bytes,
    std::string_view fileId,
    std::span<const std::uint8_t> uploadKey,
    std::string_view host,
    std::uint32_t port,
    bool group) {
    ProtoWriter ext;
    ext.varintField(1, 100);
    ext.varintField(2, 1);
    ext.nestedField(
        100,
        [&](ProtoWriter& entry) {
            entry.nestedField(
                100,
                [&](ProtoWriter& busi) {
                    busi.varintField(100, senderUin);
                    if (group) {
                        busi.varintField(200, groupUin);
                        busi.varintField(400, groupUin);
                    }
                },
                true);
            entry.nestedField(
                200,
                [&](ProtoWriter& file) {
                    file.varintField(100, fileSize);
                    file.bytesField(200, md5);
                    file.bytesField(300, checkKey);
                    file.bytesField(400, md5_10m);
                    file.bytesField(500, triSha1Bytes);
                    file.stringField(600, fileId);
                    file.bytesField(700, uploadKey);
                },
                true);
            entry.nestedField(
                300,
                [](ProtoWriter& client) {
                    client.varintField(100, 3);
                    client.stringField(200, "100");
                    client.varintField(300, 3);
                    client.stringField(400, "1.1.1");
                    client.varintField(600, 4);
                },
                true);
            entry.nestedField(
                400,
                [&](ProtoWriter& name) { name.stringField(100, fileName); },
                true);
            entry.nestedField(
                500,
                [&](ProtoWriter& hostCfg) {
                    hostCfg.nestedField(
                        200,
                        [&](ProtoWriter& one) {
                            one.nestedField(
                                1,
                                [&](ProtoWriter& url) {
                                    url.varintField(1, 1);
                                    url.stringField(2, host);
                                },
                                true);
                            one.varintField(2, port);
                        },
                        true);
                },
                true);
        },
        true);
    if (!group) {
        ext.varintField(200, 1);
    }
    return ext.take();
}

std::vector<std::uint8_t> buildOfflineFileUploadOidb(
    std::string_view senderUid,
    std::string_view receiverUid,
    std::string_view fileName,
    std::uint32_t fileSize,
    std::span<const std::uint8_t> md5,
    std::span<const std::uint8_t> md5_10m,
    std::span<const std::uint8_t> sha1,
    std::span<const std::uint8_t> triSha1Bytes) {
    ProtoWriter body;
    body.varintField(1, 1700);
    body.varintField(2, 0);
    body.nestedField(
        19,
        [&](ProtoWriter& upload) {
            upload.stringField(10, senderUid);
            upload.stringField(20, receiverUid);
            upload.varintField(30, fileSize);
            upload.stringField(40, fileName);
            upload.bytesField(50, md5_10m);
            upload.bytesField(60, sha1);
            upload.stringField(70, std::string("/") + std::string(fileName));
            upload.bytesField(110, md5);
            upload.bytesField(120, triSha1Bytes);
        },
        true);
    body.varintField(101, 3);
    body.varintField(102, 1);
    body.varintField(200, 1);
    return encodeOidb(0xe37, 1700, body.data());
}

std::expected<OfflineUploadTicket, std::string> parseOfflineFileUploadOidb(std::span<const std::uint8_t> payload) {
    auto body = oidbBody(payload, "OidbSvcTrpcTcp.0xe37_1700");
    if (!body.has_value()) return std::unexpected(body.error());
    std::span<const std::uint8_t> upload;
    eachField(*body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 19 && wt == 2) (void)reader.readBytes(upload);
        else (void)reader.skipField(wt);
    });
    OfflineUploadTicket out;
    std::int32_t code = 0;
    std::string message;
    std::string ip;
    std::uint32_t port = 80;
    eachField(upload, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 10 && wt == 0) (void)reader.readI32(code);
        else if (field == 20 && wt == 2) (void)reader.readString(message);
        else if (field == 60 && wt == 2) (void)reader.readString(ip);
        else if (field == 80 && wt == 0) (void)reader.readU32(port);
        else if (field == 90 && wt == 2) (void)reader.readString(out.uuid);
        else if (field == 100 && wt == 2) (void)reader.readBytesVec(out.uploadKey);
        else if (field == 110 && wt == 0) {
            bool exists = false;
            if (reader.readBool(exists)) out.exists = exists;
        } else if (field == 200 && wt == 2) (void)reader.readString(out.crcMedia);
        else (void)reader.skipField(wt);
    });
    if (code != 0) {
        return std::unexpected("offline file upload rejected (" + std::to_string(code) + "): " + message);
    }
    if (!ip.empty()) {
        out.uploadUrls.push_back("http://" + ip + ":" + std::to_string(port) + "/");
    }
    return out;
}

std::vector<std::uint8_t> buildPrivateFileMessage(
    std::uint64_t peerUin,
    std::string_view peerUid,
    std::string_view fileName,
    std::string_view fileUuid,
    std::string_view crcMedia,
    std::span<const std::uint8_t> md5_10m,
    std::uint64_t fileSize,
    std::uint64_t clientSequence,
    std::uint32_t random,
    std::uint32_t expireTime) {
    ProtoWriter extra;
    extra.nestedField(
        1,
        [&](ProtoWriter& file) {
            file.varintField(1, 0);
            file.stringField(3, fileUuid);
            file.bytesField(4, md5_10m);
            file.stringField(5, fileName);
            file.varintField(6, fileSize);
            file.varintField(9, 1);
            file.varintField(50, 0);
            file.varintField(55, expireTime);
            file.stringField(57, crcMedia);
        },
        true);
    ProtoWriter req;
    req.nestedField(
        1,
        [&](ProtoWriter& routing) {
            routing.nestedField(
                15,
                [&](ProtoWriter& trans) {
                    trans.varintField(1, peerUin);
                    trans.varintField(2, 4);
                    trans.stringField(8, peerUid);
                },
                true);
        },
        true);
    req.nestedField(
        2,
        [](ProtoWriter& content) {
            content.varintField(1, 1);
            content.varintField(2, 0);
            content.varintField(3, 0);
            content.varintField(4, 0);
        },
        true);
    req.nestedField(
        3,
        [&](ProtoWriter& body) { body.bytesField(2, extra.data()); },
        true);
    req.varintField(4, clientSequence);
    req.varintField(5, random);
    return req.take();
}

std::vector<std::uint8_t> buildGroupAtAllRemainOidb(std::uint64_t selfUin, std::uint64_t groupUin) {
    ProtoWriter body;
    body.varintField(1, 1);
    body.varintField(2, 2);
    body.varintField(3, 1);
    body.varintField(4, selfUin);
    body.varintField(5, groupUin);
    return encodeOidb(0x8a7, 0, body.data());
}

std::expected<GroupAtAllRemain, std::string> parseGroupAtAllRemainOidb(std::span<const std::uint8_t> payload) {
    auto body = oidbBody(payload, "OidbSvcTrpcTcp.0x8a7_0");
    if (!body.has_value()) return std::unexpected(body.error());
    GroupAtAllRemain out;
    eachField(*body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 1 && wt == 0) {
            bool can = false;
            if (reader.readBool(can)) out.canAtAll = can;
        } else if (field == 2 && wt == 0) (void)reader.readU32(out.remainForUin);
        else if (field == 3 && wt == 0) (void)reader.readU32(out.remainForGroup);
        else (void)reader.skipField(wt);
    });
    return out;
}

} // namespace deepsuki::qqnt::protocol
