#include "image.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::runtime_error av_error(const char *action, int code) {
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof(text));
    return std::runtime_error(std::string(action) + ": " + text);
}

class Decoder {
public:
    explicit Decoder(const std::string& path) {
        AVFormatContext *raw = nullptr;
        int rc = avformat_open_input(&raw, path.c_str(), nullptr, nullptr);
        if (rc < 0)
            throw av_error("Opening AVI", rc);
        format_.reset(raw);
        rc = avformat_find_stream_info(format_.get(), nullptr);
        if (rc < 0)
            throw av_error("Reading AVI streams", rc);
        const AVCodec *codec = nullptr;
        stream_ = av_find_best_stream(format_.get(), AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (stream_ < 0)
            throw av_error("Finding AVI video stream", stream_);
        context_.reset(avcodec_alloc_context3(codec));
        if (!context_)
            throw std::runtime_error("Cannot allocate AVI decoder");
        rc = avcodec_parameters_to_context(context_.get(), format_->streams[stream_]->codecpar);
        if (rc < 0)
            throw av_error("Reading AVI codec parameters", rc);
        rc = avcodec_open2(context_.get(), codec, nullptr);
        if (rc < 0)
            throw av_error("Opening AVI decoder", rc);
        frame_.reset(av_frame_alloc());
        packet_.reset(av_packet_alloc());
        if (!frame_ || !packet_)
            throw std::runtime_error("Cannot allocate AVI frame buffers");
    }

    AVFrame *next() {
        for (;;) {
            int rc = avcodec_receive_frame(context_.get(), frame_.get());
            if (rc == 0)
                return frame_.get();
            if (rc == AVERROR_EOF)
                return nullptr;
            if (rc != AVERROR(EAGAIN))
                throw av_error("Decoding AVI frame", rc);
            if (flushed_)
                throw std::runtime_error("AVI decoder stalled after end of stream");
            do {
                rc = av_read_frame(format_.get(), packet_.get());
                if (rc == AVERROR_EOF) {
                    flushed_ = true;
                    rc = avcodec_send_packet(context_.get(), nullptr);
                    if (rc < 0 && rc != AVERROR_EOF)
                        throw av_error("Flushing AVI decoder", rc);
                    break;
                }
                if (rc < 0)
                    throw av_error("Reading AVI packet", rc);
                if (packet_->stream_index != stream_) {
                    av_packet_unref(packet_.get());
                    continue;
                }
                rc = avcodec_send_packet(context_.get(), packet_.get());
                av_packet_unref(packet_.get());
                if (rc < 0)
                    throw av_error("Submitting AVI packet", rc);
                break;
            } while (true);
        }
    }
private:
    struct FormatDeleter { void operator()(AVFormatContext *p) const { avformat_close_input(&p); } };
    struct CodecDeleter { void operator()(AVCodecContext *p) const { avcodec_free_context(&p); } };
    struct FrameDeleter { void operator()(AVFrame *p) const { av_frame_free(&p); } };
    struct PacketDeleter { void operator()(AVPacket *p) const { av_packet_free(&p); } };
    std::unique_ptr<AVFormatContext, FormatDeleter> format_;
    std::unique_ptr<AVCodecContext, CodecDeleter> context_;
    std::unique_ptr<AVFrame, FrameDeleter> frame_;
    std::unique_ptr<AVPacket, PacketDeleter> packet_;
    int stream_ = -1;
    bool flushed_ = false;
};

class AviImage final : public Image {
public:
    explicit AviImage(std::string path) : path_(std::move(path)) {
        Decoder scanner(path_);
        uint64_t count = 0;
        while (AVFrame *frame = scanner.next()) {
            if (!count) {
                if (frame->width <= 0 || frame->height <= 0)
                    throw std::runtime_error("AVI has invalid frame dimensions");
                width_ = static_cast<uint32_t>(frame->width);
                height_ = static_cast<uint32_t>(frame->height);
            } else if (frame->width != static_cast<int>(width_) ||
                       frame->height != static_cast<int>(height_)) {
                throw std::runtime_error("AVI frames have differing dimensions");
            }
            if (++count > std::numeric_limits<uint32_t>::max())
                throw std::runtime_error("AVI has too many frames");
        }
        if (!count)
            throw std::runtime_error("AVI contains no video frames");
        frames_ = static_cast<uint32_t>(count);
        columns_ = std::min(frames_, 100u);
        uint64_t rows = (count + columns_ - 1) / columns_;
        for (uint32_t i = 0; i < 4; ++i) {
            uint32_t w = std::max(1u, width_ >> i);
            uint32_t h = std::max(1u, height_ >> i);
            if (static_cast<uint64_t>(w) * columns_ > UINT32_MAX ||
                static_cast<uint64_t>(h) * rows > UINT32_MAX)
                throw std::runtime_error("AVI contact sheet dimensions are too large");
            levels_.push_back({w * columns_, static_cast<uint32_t>(h * rows)});
        }
    }
    const std::vector<LevelSize>& levels() const override { return levels_; }
    std::vector<uint8_t> read(uint32_t level, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height) override {
        if (level >= levels_.size() || !width || !height || x >= levels_[level].width ||
            y >= levels_[level].height || width > levels_[level].width - x ||
            height > levels_[level].height - y ||
            static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / 4 / height)
            throw std::runtime_error("Invalid AVI region");
        std::vector<uint8_t> out(static_cast<size_t>(width) * height * 4, 0);
        for (size_t i = 3; i < out.size(); i += 4)
            out[i] = 255;
        uint32_t cell_w = std::max(1u, width_ >> level);
        uint32_t cell_h = std::max(1u, height_ >> level);
        uint32_t last_x = (x + width - 1) / cell_w;
        uint32_t last_y = (y + height - 1) / cell_h;
        for (uint32_t row = y / cell_h; row <= last_y; ++row) {
            for (uint32_t col = x / cell_w; col <= last_x; ++col) {
                uint64_t index = static_cast<uint64_t>(row) * columns_ + col;
                if (index >= frames_)
                    continue;
                const auto& pixels = frame_pixels(static_cast<uint32_t>(index), cell_w, cell_h);
                uint32_t cx = col * cell_w, cy = row * cell_h;
                uint32_t left = std::max(x, cx), top = std::max(y, cy);
                uint32_t right = std::min(x + width, cx + cell_w);
                uint32_t bottom = std::min(y + height, cy + cell_h);
                for (uint32_t py = top; py < bottom; ++py) {
                    auto src = pixels.data() + (static_cast<size_t>(py - cy) * cell_w + left - cx) * 4;
                    auto dst = out.data() + (static_cast<size_t>(py - y) * width + left - x) * 4;
                    std::copy(src, src + static_cast<size_t>(right - left) * 4, dst);
                }
            }
        }
        return out;
    }
private:
    const std::vector<uint8_t>& frame_pixels(uint32_t index, uint32_t width, uint32_t height) {
        if (cached_ && cached_index_ == index && cached_width_ == width && cached_height_ == height)
            return cached_pixels_;
        if (!decoder_ || index < next_frame_) {
            decoder_ = std::make_unique<Decoder>(path_);
            next_frame_ = 0;
        }
        AVFrame *frame = nullptr;
        while (next_frame_ <= index) {
            frame = decoder_->next();
            if (!frame)
                throw std::runtime_error("AVI ended before the requested frame");
            ++next_frame_;
        }
        if (width > static_cast<uint32_t>(std::numeric_limits<int>::max() / 4) ||
            static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / 4 / height)
            throw std::runtime_error("AVI frame is too large");
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
        SwsContext *raw = sws_getContext(frame->width, frame->height,
                                         static_cast<AVPixelFormat>(frame->format),
                                         static_cast<int>(width), static_cast<int>(height),
                                         AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!raw)
            throw std::runtime_error("Cannot convert AVI frame pixels");
        std::unique_ptr<SwsContext, decltype(&sws_freeContext)> converter(raw, &sws_freeContext);
        uint8_t *destination[] = {pixels.data(), nullptr, nullptr, nullptr};
        int stride[] = {static_cast<int>(width * 4), 0, 0, 0};
        if (sws_scale(converter.get(), frame->data, frame->linesize, 0, frame->height,
                      destination, stride) != static_cast<int>(height))
            throw std::runtime_error("Could not scale AVI frame");
        cached_pixels_ = std::move(pixels);
        cached_index_ = index;
        cached_width_ = width;
        cached_height_ = height;
        cached_ = true;
        return cached_pixels_;
    }
    std::string path_;
    uint32_t width_ = 0, height_ = 0, frames_ = 0, columns_ = 0, next_frame_ = 0;
    std::vector<LevelSize> levels_;
    std::unique_ptr<Decoder> decoder_;
    bool cached_ = false;
    uint32_t cached_index_ = 0, cached_width_ = 0, cached_height_ = 0;
    std::vector<uint8_t> cached_pixels_;
};
}

std::unique_ptr<Image> open_avi_image(const std::string& path) {
    return std::make_unique<AviImage>(path);
}
