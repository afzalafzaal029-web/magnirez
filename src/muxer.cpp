#include "resolution_converter/muxer.hpp"

#include "resolution_converter/common.hpp"

#include <algorithm>
#include <cstring>
#include <system_error>
#include <utility>

extern "C" {
#include <libavutil/time.h>
}

#ifdef _WIN32
#include <windows.h>
#endif

namespace upscaler {
namespace {

[[nodiscard]] std::string streamTypeName(AVMediaType type) {
    switch (type) {
    case AVMEDIA_TYPE_VIDEO:
        return "video";
    case AVMEDIA_TYPE_AUDIO:
        return "audio";
    case AVMEDIA_TYPE_SUBTITLE:
        return "subtitle";
    default:
        return "media";
    }
}

void copyCodedSideData(const AVStream& source, AVStream& destination) {
    static constexpr AVPacketSideDataType kCopiedTypes[] = {
        AV_PKT_DATA_DISPLAYMATRIX,
        AV_PKT_DATA_MASTERING_DISPLAY_METADATA,
        AV_PKT_DATA_CONTENT_LIGHT_LEVEL,
        AV_PKT_DATA_AMBIENT_VIEWING_ENVIRONMENT,
        AV_PKT_DATA_ICC_PROFILE,
    };

    for (const AVPacketSideDataType type : kCopiedTypes) {
        const AVPacketSideData* sideData = av_packet_side_data_get(
            source.codecpar->coded_side_data,
            source.codecpar->nb_coded_side_data, type);
        if (sideData == nullptr || sideData->size == 0) {
            continue;
        }

        AVPacketSideData* destinationData = av_packet_side_data_new(
            &destination.codecpar->coded_side_data,
            &destination.codecpar->nb_coded_side_data, type, sideData->size, 0);
        if (destinationData == nullptr) {
            throw std::bad_alloc();
        }
        std::memcpy(destinationData->data, sideData->data, sideData->size);
    }
}

void copyStreamMetadata(const AVStream& source, AVStream& destination) {
    if (source.metadata != nullptr) {
        throwIfError(av_dict_copy(&destination.metadata, source.metadata, 0),
                     "Copying stream metadata");
    }
}

}  // namespace

Muxer::Muxer(const std::filesystem::path& outputPath, bool overwrite,
             bool faststart)
    : outputPath_(outputPath), overwrite_(overwrite), faststart_(faststart) {
    if (outputPath_.empty()) {
        throw Error("The output path is empty.");
    }
    if (outputPath_.extension().empty()) {
        throw Error("The output path must have a file extension so the "
                    "container can be selected.");
    }

    std::error_code error;
    if (std::filesystem::is_directory(outputPath_, error)) {
        throw Error("The output path is a directory: '" +
                    pathToUtf8(outputPath_) + "'.");
    }
    if (std::filesystem::exists(outputPath_, error) && !overwrite_) {
        throw Error("The output file already exists: '" +
                    pathToUtf8(outputPath_) +
                    "'. Use -y/--overwrite to replace it.");
    }

    const std::filesystem::path parent = outputPath_.parent_path().empty()
                                             ? std::filesystem::path(".")
                                             : outputPath_.parent_path();
    std::filesystem::create_directories(parent, error);
    if (error && !std::filesystem::is_directory(parent)) {
        throw Error("Could not create the output directory '" +
                    pathToUtf8(parent) + "': " + error.message());
    }

    const std::string baseName = pathToUtf8(outputPath_.stem());
    const std::string extension = pathToUtf8(outputPath_.extension());
    const std::string uniqueSeed = std::to_string(av_gettime_relative());
    for (int attempt = 0; attempt < 1000; ++attempt) {
        std::string candidateName = baseName + ".upscaling-" + uniqueSeed;
        if (attempt > 0) {
            candidateName += "-" + std::to_string(attempt);
        }
        candidateName += extension;
        tempPath_ = parent / pathFromUtf8(candidateName);
        error.clear();
        if (!std::filesystem::exists(tempPath_, error)) {
            break;
        }
        if (attempt == 999) {
            throw Error("Could not create a unique temporary output file.");
        }
    }

    AVFormatContext* raw = nullptr;
    const int allocateResult = avformat_alloc_output_context2(
        &raw, nullptr, nullptr, pathToUtf8(tempPath_).c_str());
    if (allocateResult < 0 || raw == nullptr) {
        throw Error("Unable to select an output container for '" +
                    pathToUtf8(outputPath_) +
                    "'. Use a standard extension such as .mp4 or .mkv. (" +
                    ffmpegErrorString(allocateResult) + ")");
    }
    context_.reset(raw);

    if ((context_->oformat->flags & AVFMT_NOFILE) != 0) {
        throw Error("The selected output format '" + formatName() +
                    "' does not write to a single file.");
    }

    const int openResult =
        avio_open2(&context_->pb, pathToUtf8(tempPath_).c_str(),
                   AVIO_FLAG_WRITE, nullptr, nullptr);
    throwIfError(openResult, "Opening output file '" + pathToUtf8(tempPath_) +
                                 "'");

    // Let the muxer request automatic bitstream filters (for example
    // aac_adtstoasc when copying ADTS AAC from MPEG-TS into MP4).
    context_->flags |= AVFMT_FLAG_AUTO_BSF;

    logDebug("Muxer: format=" + formatName() +
             ", temporary output=" + pathToUtf8(tempPath_));
}

Muxer::~Muxer() {
    if (!finished_) {
        closeIo();
        removeTemp();
    }
}

std::string Muxer::formatName() const {
    if (context_ == nullptr || context_->oformat == nullptr) {
        return "unknown";
    }
    if (context_->oformat->long_name != nullptr) {
        return context_->oformat->long_name;
    }
    return context_->oformat->name != nullptr ? context_->oformat->name
                                              : "unknown";
}

bool Muxer::supportsCodec(AVCodecID codecId) const {
    if (context_ == nullptr || context_->oformat == nullptr) {
        return false;
    }
    const int result =
        avformat_query_codec(context_->oformat, codecId, FF_COMPLIANCE_NORMAL);
    if (result >= 0) {
        return result > 0;
    }
    // Unknown to the query API; let the muxer decide during write_header().
    return true;
}

bool Muxer::usesMovFlags() const noexcept {
    if (context_ == nullptr || context_->oformat == nullptr ||
        context_->oformat->name == nullptr) {
        return false;
    }
    static constexpr const char* kMovNames[] = {
        "mov", "mp4",     "m4a",  "3gp", "3g2",
        "psp", "ipod",    "ismv", "f4v",
    };
    for (const char* name : kMovNames) {
        if (std::strcmp(context_->oformat->name, name) == 0) {
            return true;
        }
    }
    return false;
}

void Muxer::copyMetadata(const AVFormatContext& input) {
    if (input.metadata != nullptr) {
        throwIfError(av_dict_copy(&context_->metadata, input.metadata, 0),
                     "Copying file metadata");
    }
    av_dict_set(&context_->metadata, "encoder", nullptr, 0);
}

void Muxer::copyChapters(const AVFormatContext& input) {
    if (input.nb_chapters == 0) {
        return;
    }

    auto** chapters = static_cast<AVChapter**>(av_realloc_array(
        context_->chapters, input.nb_chapters, sizeof(AVChapter*)));
    if (chapters == nullptr) {
        throw std::bad_alloc();
    }
    context_->chapters = chapters;
    context_->nb_chapters = 0;

    for (unsigned index = 0; index < input.nb_chapters; ++index) {
        const AVChapter* source = input.chapters[index];
        if (source == nullptr) {
            continue;
        }
        if (source->start < 0 || source->end <= source->start) {
            logDebug("Skipping invalid chapter #" + std::to_string(index) + ".");
            continue;
        }

        auto* destination =
            static_cast<AVChapter*>(av_mallocz(sizeof(AVChapter)));
        if (destination == nullptr) {
            throw std::bad_alloc();
        }
        destination->id = source->id;
        destination->time_base = source->time_base;
        destination->start = source->start;
        destination->end = source->end;

        if (source->metadata != nullptr) {
            const int copyResult =
                av_dict_copy(&destination->metadata, source->metadata, 0);
            if (copyResult < 0) {
                av_free(destination);
                throw std::bad_alloc();
            }
        }

        context_->chapters[context_->nb_chapters++] = destination;
    }

    logDebug("Copied " + std::to_string(context_->nb_chapters) +
             " chapter(s) to the output.");
}

AVStream* Muxer::addVideoStream(const AVCodecContext& encoder,
                                const AVStream& source) {
    AVStream* stream = avformat_new_stream(context_.get(), nullptr);
    if (stream == nullptr) {
        throw std::bad_alloc();
    }

    throwIfError(avcodec_parameters_from_context(stream->codecpar, &encoder),
                 "Copying video encoder parameters to the output stream");
    stream->time_base = encoder.time_base;
    stream->avg_frame_rate = encoder.framerate;
    stream->r_frame_rate = encoder.framerate;
    stream->sample_aspect_ratio = AVRational{1, 1};
    stream->codecpar->sample_aspect_ratio = AVRational{1, 1};
    stream->codecpar->codec_tag = 0;
    stream->disposition =
        source.disposition & ~AV_DISPOSITION_ATTACHED_PIC;
    stream->id = source.id;
    copyStreamMetadata(source, *stream);
    // Deliberately do not copy the source's coded side data (display matrix,
    // HDR metadata, ICC profile): the video is re-encoded and frames are
    // scaled, so the source's container-level transforms no longer apply.
    return stream;
}

AVStream* Muxer::addEncodedAudioStream(const AVCodecContext& encoder,
                                       const AVStream& source) {
    AVStream* stream = avformat_new_stream(context_.get(), nullptr);
    if (stream == nullptr) {
        throw std::bad_alloc();
    }

    throwIfError(avcodec_parameters_from_context(stream->codecpar, &encoder),
                 "Copying audio encoder parameters to the output stream");
    stream->time_base = encoder.time_base;
    stream->codecpar->codec_tag = 0;
    stream->disposition = source.disposition;
    stream->id = source.id;
    copyStreamMetadata(source, *stream);
    return stream;
}

AVStream* Muxer::addCopiedStream(const AVStream& source, AVMediaType type) {
    if (source.codecpar->codec_type != type) {
        throw Error("Internal error: requested a copied " +
                    streamTypeName(type) + " stream but the source stream is " +
                    streamTypeName(source.codecpar->codec_type) + ".");
    }

    AVStream* stream = avformat_new_stream(context_.get(), nullptr);
    if (stream == nullptr) {
        throw std::bad_alloc();
    }

    throwIfError(avcodec_parameters_copy(stream->codecpar, source.codecpar),
                 "Copying " + streamTypeName(type) + " stream parameters");
    // Let the output muxer choose a codec tag valid for the target container.
    stream->codecpar->codec_tag = 0;
    if (type == AVMEDIA_TYPE_AUDIO) {
        const int channels = stream->codecpar->ch_layout.nb_channels;
        if (channels > 0 &&
            (stream->codecpar->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC ||
             !av_channel_layout_check(&stream->codecpar->ch_layout))) {
            av_channel_layout_uninit(&stream->codecpar->ch_layout);
            av_channel_layout_default(&stream->codecpar->ch_layout, channels);
        }
    }
    stream->time_base = source.time_base;
    stream->avg_frame_rate = source.avg_frame_rate;
    stream->sample_aspect_ratio = source.sample_aspect_ratio;
    stream->disposition = source.disposition;
    stream->id = source.id;
    copyStreamMetadata(source, *stream);
    copyCodedSideData(source, *stream);
    return stream;
}

void Muxer::writeHeader() {
    if (headerWritten_) {
        throw Error("The output header was written more than once.");
    }

    AVDictionary* options = nullptr;
    if (faststart_ && usesMovFlags()) {
        const int setResult = av_dict_set(&options, "movflags", "+faststart", 0);
        if (setResult < 0) {
            av_dict_free(&options);
            throw std::bad_alloc();
        }
    }

    const int result = avformat_write_header(context_.get(), &options);
    av_dict_free(&options);
    throwIfError(result, "Writing the output header for '" +
                             pathToUtf8(outputPath_) + "'");
    if (context_->pb != nullptr && context_->pb->error < 0) {
        throw FfmpegError(context_->pb->error, "Writing the output header");
    }
    headerWritten_ = true;
}

void Muxer::writePacket(AVPacket& packet, AVStream& outputStream,
                        AVRational sourceTimeBase) {
    if (!headerWritten_) {
        throw Error("Attempted to write a packet before the output header.");
    }

    packet.stream_index = outputStream.index;
    if (sourceTimeBase.num > 0 && sourceTimeBase.den > 0 &&
        (sourceTimeBase.num != outputStream.time_base.num ||
         sourceTimeBase.den != outputStream.time_base.den)) {
        const auto rescaleTimestamp = [&](int64_t timestamp) -> int64_t {
            return timestamp == AV_NOPTS_VALUE
                       ? AV_NOPTS_VALUE
                       : av_rescale_q(timestamp, sourceTimeBase,
                                      outputStream.time_base);
        };
        packet.pts = rescaleTimestamp(packet.pts);
        packet.dts = rescaleTimestamp(packet.dts);
        if (packet.duration > 0) {
            packet.duration = av_rescale_q(packet.duration, sourceTimeBase,
                                           outputStream.time_base);
        }
    }
    packet.time_base = outputStream.time_base;

    const int result =
        av_interleaved_write_frame(context_.get(), &packet);
    throwIfError(result, "Writing a " +
                             streamTypeName(outputStream.codecpar->codec_type) +
                             " packet to the output");
}

void Muxer::finish() {
    if (finished_) {
        return;
    }
    if (!headerWritten_) {
        closeIo();
        removeTemp();
        throw Error("The output was finalized before a header was written.");
    }

    const int trailerResult = av_write_trailer(context_.get());
    if (trailerResult < 0) {
        closeIo();
        removeTemp();
        throw FfmpegError(trailerResult, "Finalizing the output file");
    }

    int closeResult = 0;
    if (context_->pb != nullptr) {
        closeResult = avio_closep(&context_->pb);
    }
    context_.reset();

    if (closeResult < 0) {
        removeTemp();
        throw FfmpegError(closeResult, "Closing the output file");
    }

    replaceOutput();
    finished_ = true;
}

void Muxer::closeIo() noexcept {
    if (context_ != nullptr && context_->pb != nullptr) {
        avio_closep(&context_->pb);
    }
    context_.reset();
}

void Muxer::removeTemp() noexcept {
    if (!tempPath_.empty()) {
        std::error_code error;
        std::filesystem::remove(tempPath_, error);
    }
}

void Muxer::replaceOutput() {
#ifdef _WIN32
    if (!MoveFileExW(tempPath_.native().c_str(), outputPath_.native().c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD errorCode = GetLastError();
        const std::error_code error(static_cast<int>(errorCode),
                                    std::system_category());
        throw Error("Could not move the temporary output into place at '" +
                    pathToUtf8(outputPath_) + "': " + error.message());
    }
#else
    std::error_code error;
    std::filesystem::rename(tempPath_, outputPath_, error);
    if (error) {
        std::filesystem::remove(outputPath_, error);
        error.clear();
        std::filesystem::rename(tempPath_, outputPath_, error);
        if (error) {
            throw Error("Could not move the temporary output into place at '" +
                        pathToUtf8(outputPath_) + "': " + error.message());
        }
    }
#endif
}

}  // namespace upscaler
