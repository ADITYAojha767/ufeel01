#include "Utils/VideoFileReader.hpp"

#include "Utils/Utf8Path.hpp"
#include "opencv2/core/mat.hpp"
#include "opencv2/imgcodecs.hpp"
#include "opencv2/videoio.hpp"
#include "opencv2/videoio/registry.hpp"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

namespace
{

constexpr double kFallbackFramesPerSecond = 30.0;
constexpr double kMinimumFramesPerSecond = 1.0;
constexpr std::chrono::seconds kMaximumDelay{1};

// CAP_IMAGES accepts a single %d or %u with optional padding and a one-digit
// width. It tries frame zero, then frame one. Probe those files without
// passing a missing path (or a literal '%' in a directory name) to OpenCV.
auto hasFirstFrame(
    const std::string& pattern
) -> bool
{
    const auto start = pattern.find('%');
    if (start == std::string::npos || start != pattern.rfind('%'))
    {
        return false;
    }
    auto rest = std::string_view(pattern).substr(start + 1);
    const bool zeroPad = rest.starts_with('0');
    if (zeroPad)
    {
        rest.remove_prefix(1);
    }
    std::string padding;
    if (!rest.empty() && rest.front() >= '1' && rest.front() <= '9')
    {
        padding.assign(static_cast<std::size_t>(rest.front() - '1'), zeroPad ? '0' : ' ');
        rest.remove_prefix(1);
    }
    if (!rest.starts_with('d') && !rest.starts_with('u'))
    {
        return false;
    }
    const auto prefix = pattern.substr(0, start) + padding;
    const auto suffix = std::string(rest.substr(1));
    std::error_code error;
    return std::filesystem::is_regular_file(pathFromUtf8(prefix + '0' + suffix), error) ||
           std::filesystem::is_regular_file(pathFromUtf8(prefix + '1' + suffix), error);
}

auto open(
    cv::VideoCapture& capture, const std::string& utf8Path
) -> bool
{
    const auto file = pathFromUtf8(utf8Path);
    const std::string path = narrowPath(file);
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error))
    {
        return hasFirstFrame(utf8Path) && capture.open(path, cv::CAP_IMAGES);
    }
    if (cv::haveImageReader(path))
    {
        return capture.open(path, cv::CAP_IMAGES);
    }
    if (capture.open(path, cv::CAP_OPENCV_MJPEG))
    {
        return true;
    }
    for (const cv::VideoCaptureAPIs backend : cv::videoio_registry::getStreamBackends())
    {
        if (backend != cv::CAP_IMAGES && backend != cv::CAP_OPENCV_MJPEG &&
            capture.open(path, backend))
        {
            return true;
        }
    }
    return false;
}

} // namespace

VideoFileReader::VideoFileReader(
    const std::string& path, bool loop
)
    : loop_(loop)
{
    if (path.empty() || !open(capture_, path))
    {
        throw std::runtime_error(
            "Cannot open the video file '" + path +
            "': use an MJPEG .avi video or an image sequence (frame_000.png, frame_001.png...)"
        );
    }

    bool const isImageSequence =
        static_cast<int>(capture_.get(cv::CAP_PROP_BACKEND)) == cv::CAP_IMAGES;
    double framesPerSecond = capture_.get(cv::CAP_PROP_FPS);
    // ! opencv reports 1 frame per second for every image sequence
    if (isImageSequence || !std::isfinite(framesPerSecond) ||
        framesPerSecond < kMinimumFramesPerSecond)
    {
        framesPerSecond = kFallbackFramesPerSecond;
    }
    period_ = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1.0 / framesPerSecond)
    );
    if (isImageSequence)
    {
        imageCount_ = static_cast<std::int64_t>(capture_.get(cv::CAP_PROP_FRAME_COUNT));
    }
    restartClock();
}

auto VideoFileReader::grab() -> bool
{
    const auto due = start_ + (frameIndex_ * period_);
    const auto now = Clock::now();
    if (now < due)
    {
        std::this_thread::sleep_until(due);
    }
    else if (now - due > kMaximumDelay)
    {
        start_ = now - (frameIndex_ * period_);
    }

    const bool pastLastImage = imageCount_ > 0 && frameIndex_ >= imageCount_;
    if (!pastLastImage && capture_.grab())
    {
        ++frameIndex_;
        return true;
    }

    if (!loop_ || !capture_.set(cv::CAP_PROP_POS_FRAMES, 0.0) || !capture_.grab())
    {
        return false;
    }

    restartClock();
    ++frameIndex_;
    return true;
}

auto VideoFileReader::framePeriod() const -> Clock::duration
{
    return period_;
}

auto VideoFileReader::retrieve(
    cv::Mat& frame
) -> bool
{
    return capture_.retrieve(frame) && !frame.empty();
}

void VideoFileReader::restartClock()
{
    start_ = Clock::now();
    frameIndex_ = 0;
}
