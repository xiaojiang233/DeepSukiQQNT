#pragma once

#include "deepsuki/qqnt/logging/event_log.hpp"

#include <cstdint>
#include <iosfwd>
#include <mutex>
#include <string>
#include <string_view>

namespace deepsuki::qqnt::logging {

enum class Level {
    Info,
    Success,
    Warn,
    Error,
    Event,
};

enum class ColorMode {
    Auto,
    Always,
    Never,
};

// Centralized thread-safe console logger with level/category ANSI color differentiation.
class ConsoleLogger {
public:
    ConsoleLogger();
    ConsoleLogger(std::ostream& out, std::ostream& err, ColorMode mode = ColorMode::Auto);

    // Configures terminal UTF-8/VT mode when running on an interactive console.
    // Returns true if stdout is an interactive TTY.
    bool initConsole();

    void log(Level level, std::string_view tag, std::string_view message);
    void info(std::string_view tag, std::string_view message);
    void success(std::string_view tag, std::string_view message);
    void warn(std::string_view tag, std::string_view message);
    void error(std::string_view tag, std::string_view message);
    void event(std::string_view tag, std::string_view message);

    // Logs to console and optionally appends a plain-text entry to EventLog for WebUI.
    void record(EventLog* webuiLog,
                Level level,
                std::string_view tag,
                std::string_view consoleMessage,
                std::string_view webuiMessage = {},
                std::string_view webuiCategory = "session");

    void message(std::int64_t messageId,
                 bool isGroup,
                 std::uint64_t peerUin,
                 std::uint64_t senderUin,
                 std::string_view senderName,
                 std::string_view text);

    void banner(std::string_view divider,
                std::string_view title,
                std::string_view notice,
                std::string_view url);

    // Writes pre-formatted multi-line output (such as a terminal QR block) under the logger mutex.
    void writeRaw(std::string_view rawText, bool toStderr = false);

    bool colorEnabled(bool isStderr) const;
    std::string formatLine(Level level, std::string_view tag, std::string_view message, bool useColor) const;
    std::string formatMessageLine(std::int64_t messageId,
                                  bool isGroup,
                                  std::uint64_t peerUin,
                                  std::uint64_t senderUin,
                                  std::string_view senderName,
                                  std::string_view text,
                                  bool useColor) const;

private:
    std::ostream& out_;
    std::ostream& err_;
    ColorMode mode_;
    mutable std::mutex mutex_;
};

ConsoleLogger& console();

}  // namespace deepsuki::qqnt::logging
