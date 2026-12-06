#include "deepsuki/qqnt/logging/console_logger.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace deepsuki::qqnt::logging {
namespace {

constexpr const char* kReset = "\x1b[0m";
constexpr const char* kDim = "\x1b[2m";
constexpr const char* kGreen = "\x1b[32m";
constexpr const char* kCyan = "\x1b[36m";
constexpr const char* kBoldRed = "\x1b[1;31m";
constexpr const char* kBoldGreen = "\x1b[1;32m";
constexpr const char* kBoldYellow = "\x1b[1;33m";
constexpr const char* kBoldBlue = "\x1b[1;34m";
constexpr const char* kBoldMagenta = "\x1b[1;35m";
constexpr const char* kBoldCyan = "\x1b[1;36m";
constexpr const char* kBoldWhite = "\x1b[1;37m";

bool envNonEmpty(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0';
}

bool envForceColor() {
    for (const char* name : {"CLICOLOR_FORCE", "FORCE_COLOR"}) {
        const char* value = std::getenv(name);
        if (value != nullptr && *value != '\0' && std::string_view(value) != "0") {
            return true;
        }
    }
    return false;
}

bool isTty(bool isStderr) {
#ifdef _WIN32
    return ::_isatty(::_fileno(isStderr ? stderr : stdout)) != 0;
#else
    if (const char* term = std::getenv("TERM");
        term != nullptr && std::string_view(term) == "dumb") {
        return false;
    }
    return ::isatty(isStderr ? STDERR_FILENO : STDOUT_FILENO) != 0;
#endif
}

std::string currentClock() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[16];
    if (std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm) == 0) {
        return "--:--:--";
    }
    return buf;
}

const char* tagStyle(std::string_view tag, Level level) {
    if (level == Level::Error) {
        return kBoldRed;
    }
    if (level == Level::Warn) {
        return kBoldYellow;
    }
    if (tag == "notice") {
        return kBoldMagenta;
    }
    if (tag == "request" || tag == "shutdown") {
        return kBoldYellow;
    }
    if (tag == "qr") {
        return level == Level::Event ? kBoldMagenta : kBoldYellow;
    }
    if (tag == "onebot") {
        return kBoldBlue;
    }
    if (tag == "session") {
        return level == Level::Success ? kBoldGreen : kCyan;
    }
    if (tag == "sync" || tag == "image") {
        return level == Level::Success ? kGreen : kCyan;
    }
    if (tag == "init" || tag == "config" || tag == "management") {
        return level == Level::Success ? kBoldGreen : kBoldCyan;
    }
    switch (level) {
        case Level::Success: return kBoldGreen;
        case Level::Event: return kBoldMagenta;
        case Level::Info:
        default: return kBoldCyan;
    }
}

void appendStyled(std::string& out, bool useColor, const char* sgr, std::string_view text) {
    if (useColor && sgr && *sgr) {
        out.append(sgr);
        out.append(text);
        out.append(kReset);
    } else {
        out.append(text);
    }
}

const char* eventLogLevelName(Level level) {
    switch (level) {
        case Level::Warn: return "warn";
        case Level::Error: return "error";
        case Level::Info:
        case Level::Success:
        case Level::Event:
        default: return "info";
    }
}

bool usesStderr(Level level) {
    return level == Level::Warn || level == Level::Error;
}

}  // namespace

ConsoleLogger::ConsoleLogger() : out_(std::cout), err_(std::cerr), mode_(ColorMode::Auto) {}

ConsoleLogger::ConsoleLogger(std::ostream& out, std::ostream& err, ColorMode mode)
    : out_(out), err_(err), mode_(mode) {}

bool ConsoleLogger::initConsole() {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    bool consoleOut = false;
    for (DWORD handleId : {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
        HANDLE handle = GetStdHandle(handleId);
        if (handle == INVALID_HANDLE_VALUE || handle == nullptr) {
            continue;
        }
        DWORD mode = 0;
        if (GetConsoleMode(handle, &mode)) {
            if (handleId == STD_OUTPUT_HANDLE) {
                consoleOut = true;
            }
#ifdef ENABLE_VIRTUAL_TERMINAL_PROCESSING
            SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#endif
        }
    }
    return consoleOut && ::_isatty(::_fileno(stdout)) != 0;
#else
    return ::isatty(STDOUT_FILENO) != 0;
#endif
}

bool ConsoleLogger::colorEnabled(bool isStderr) const {
    if (mode_ == ColorMode::Always) {
        return true;
    }
    if (mode_ == ColorMode::Never) {
        return false;
    }
    if (envNonEmpty("NO_COLOR")) {
        return false;
    }
    if (envForceColor()) {
        return true;
    }
    if (const char* clicolor = std::getenv("CLICOLOR");
        clicolor != nullptr && std::string_view(clicolor) == "0") {
        return false;
    }
    return isTty(isStderr);
}

std::string ConsoleLogger::formatLine(Level level, std::string_view tag, std::string_view message, bool useColor) const {
    std::string line;
    line.reserve(tag.size() + message.size() + 32);
    appendStyled(line, useColor, kDim, currentClock());
    line.push_back(' ');

    std::string bracketed;
    bracketed.reserve(tag.size() + 2);
    bracketed.push_back('[');
    bracketed.append(tag);
    bracketed.push_back(']');
    appendStyled(line, useColor, tagStyle(tag, level), bracketed);

    if (!message.empty()) {
        line.push_back(' ');
        if (level == Level::Error) {
            appendStyled(line, useColor, kBoldRed, message);
        } else if (level == Level::Success && tag == "session" && message.rfind("Online!", 0) == 0) {
            appendStyled(line, useColor, kBoldGreen, "Online!");
            line.append(message.substr(7));
        } else {
            line.append(message);
        }
    }
    return line;
}

std::string ConsoleLogger::formatMessageLine(std::int64_t messageId,
                                             bool isGroup,
                                             std::uint64_t peerUin,
                                             std::uint64_t senderUin,
                                             std::string_view senderName,
                                             std::string_view text,
                                             bool useColor) const {
    std::string line;
    line.reserve(text.size() + 80);
    appendStyled(line, useColor, kDim, currentClock());
    line.push_back(' ');

    appendStyled(line, useColor, kBoldGreen, "[msg#" + std::to_string(messageId) + "]");
    line.push_back(' ');

    if (isGroup) {
        appendStyled(line, useColor, kBoldCyan, "[group:" + std::to_string(peerUin) + "]");
        line.push_back(' ');
        appendStyled(line, useColor, kBoldYellow, std::to_string(senderUin) + "(" + std::string(senderName) + ")");
    } else {
        appendStyled(line, useColor, kBoldMagenta, "[private:" + std::to_string(senderUin) + "]");
        line.push_back(' ');
        appendStyled(line, useColor, kBoldYellow, "(" + std::string(senderName) + ")");
    }
    line.append(": ");
    line.append(text);
    return line;
}

void ConsoleLogger::log(Level level, std::string_view tag, std::string_view message) {
    const bool toErr = usesStderr(level);
    const std::string line = formatLine(level, tag, message, colorEnabled(toErr));
    std::lock_guard lock(mutex_);
    std::ostream& target = toErr ? err_ : out_;
    target << line << '\n';
    target.flush();
}

void ConsoleLogger::info(std::string_view tag, std::string_view message) {
    log(Level::Info, tag, message);
}

void ConsoleLogger::success(std::string_view tag, std::string_view message) {
    log(Level::Success, tag, message);
}

void ConsoleLogger::warn(std::string_view tag, std::string_view message) {
    log(Level::Warn, tag, message);
}

void ConsoleLogger::error(std::string_view tag, std::string_view message) {
    log(Level::Error, tag, message);
}

void ConsoleLogger::event(std::string_view tag, std::string_view message) {
    log(Level::Event, tag, message);
}

void ConsoleLogger::record(EventLog* webuiLog,
                           Level level,
                           std::string_view tag,
                           std::string_view consoleMessage,
                           std::string_view webuiMessage,
                           std::string_view webuiCategory) {
    if (!consoleMessage.empty()) {
        log(level, tag, consoleMessage);
    }
    if (webuiLog != nullptr && !webuiMessage.empty()) {
        webuiLog->append(eventLogLevelName(level), webuiMessage, webuiCategory);
    }
}

void ConsoleLogger::message(std::int64_t messageId,
                            bool isGroup,
                            std::uint64_t peerUin,
                            std::uint64_t senderUin,
                            std::string_view senderName,
                            std::string_view text) {
    const std::string line = formatMessageLine(
        messageId, isGroup, peerUin, senderUin, senderName, text, colorEnabled(false));
    std::lock_guard lock(mutex_);
    out_ << line << '\n';
    out_.flush();
}

void ConsoleLogger::banner(std::string_view divider,
                           std::string_view title,
                           std::string_view notice,
                           std::string_view url) {
    const bool useColor = colorEnabled(false);
    std::string out;
    auto push = [&](const char* sgr, std::string_view text) {
        appendStyled(out, useColor, sgr, text);
        out.push_back('\n');
    };
    push(kBoldCyan, divider);
    push(kBoldWhite, title);
    push(kBoldCyan, divider);
    push(kBoldYellow, notice);
    push(kCyan, url);
    push(kBoldCyan, divider);

    std::lock_guard lock(mutex_);
    out_ << out;
    out_.flush();
}

void ConsoleLogger::writeRaw(std::string_view rawText, bool toStderr) {
    std::lock_guard lock(mutex_);
    std::ostream& target = toStderr ? err_ : out_;
    target << rawText;
    target.flush();
}

ConsoleLogger& console() {
    static ConsoleLogger instance;
    return instance;
}

}  // namespace deepsuki::qqnt::logging
