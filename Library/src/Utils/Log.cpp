#include "Utils/Log.hpp"

#include <chrono>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace
{

auto handlerMutex() -> std::shared_mutex&
{
    static std::shared_mutex mutex;
    return mutex;
}

auto currentHandler() -> LogHandler&
{
    static LogHandler handler;
    return handler;
}

constexpr auto label(
    LogLevel level
) noexcept -> std::string_view
{
    switch (level)
    {
    case LogLevel::Debug:
        return "debug";
    case LogLevel::Info:
        return "info";
    case LogLevel::Warning:
        return "warning";
    case LogLevel::Error:
        return "error";
    }
    return "log";
}

auto utcTimestamp() -> std::string
{
    const auto now =
        std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
    const auto today = std::chrono::floor<std::chrono::days>(now);
    const std::chrono::year_month_day date(today);
    const std::chrono::hh_mm_ss time(now - today);

    std::ostringstream text;
    text << std::setfill('0') << static_cast<int>(date.year()) << '-' << std::setw(2)
         << static_cast<unsigned>(date.month()) << '-' << std::setw(2)
         << static_cast<unsigned>(date.day()) << 'T' << std::setw(2) << time.hours().count() << ':'
         << std::setw(2) << time.minutes().count() << ':' << std::setw(2) << time.seconds().count()
         << '.' << std::setw(3) << time.subseconds().count() << 'Z';
    return text.str();
}

void writeToStderr(
    LogLevel level, std::string_view message
) noexcept
{
    try
    {
        std::cerr << utcTimestamp() + " [UFeel] ";
    }
    catch (...)
    {
        std::cerr << "[UFeel] ";
    }
    std::cerr << label(level) << ": " << message << '\n';
}

} // namespace

void setLogHandler(
    LogHandler handler
)
{
    const std::unique_lock lock(handlerMutex());
    currentHandler() = std::move(handler);
}

void logMessage(
    LogLevel level, std::string_view message
) noexcept
{
    try
    {
        const std::shared_lock lock(handlerMutex());
        if (const auto& handler = currentHandler())
        {
            handler(level, message);
            return;
        }
    }
    catch (...)
    {
        writeToStderr(LogLevel::Error, "The log handler failed");
    }

    writeToStderr(level, message);
}
