// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/fmt/sfd/sfd.h>

#include <sonar/base/memory.hpp>
#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/fs.h>
#include <sonar/log.h>

#include <cstdint>
#include <cstring>

#if defined(SONAR_SFD_FFMPEG) && SONAR_SFD_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}
#else
#include "mpeg1_decoder.hpp"
#endif

struct sl_sfd_player {
    sonar::Vector<sonar::String> queue;
    size_t next_index = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    float fps = 29.97f;
    bool ended = false;
    sl_file file{0};
    uint64_t file_size = 0;
#if defined(SONAR_SFD_FFMPEG) && SONAR_SFD_FFMPEG
    uint64_t file_pos = 0;
    AVIOContext* avio = nullptr;
    AVFormatContext* fmt = nullptr;
    AVCodecContext* codec = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* packet = nullptr;
    SwsContext* sws = nullptr;
    uint32_t sws_in_w = 0;
    uint32_t sws_in_h = 0;
    int sws_in_fmt = -1;
    uint32_t sws_out_w = 0;
    uint32_t sws_out_h = 0;
    int sws_out_fmt = -1;
    int video_stream = -1;
    bool draining = false;
#else
    sonar::sfd::Mpeg1Decoder mpeg1;
    bool stream_open = false;
#endif
};

namespace {

#if defined(SONAR_SFD_FFMPEG) && SONAR_SFD_FFMPEG
constexpr int avio_buffer_size = 64 * 1024;

int vfs_read(void* opaque, uint8_t* buf, int buf_size) {
    auto* p = static_cast<sl_sfd_player*>(opaque);
    if (!p || !p->file.id || buf_size <= 0)
        return AVERROR_EOF;
    if (p->file_pos >= p->file_size)
        return AVERROR_EOF;
    size_t want = static_cast<size_t>(buf_size);
    const uint64_t remain = p->file_size - p->file_pos;
    if (want > remain)
        want = static_cast<size_t>(remain);
    size_t got = 0;
    const sl_result r = sl_fs_read(p->file, p->file_pos, buf, want, &got);
    if (r != SL_OK || got == 0)
        return AVERROR_EOF;
    p->file_pos += got;
    return static_cast<int>(got);
}

int64_t vfs_seek(void* opaque, int64_t offset, int whence) {
    auto* p = static_cast<sl_sfd_player*>(opaque);
    if (!p || !p->file.id)
        return AVERROR(EINVAL);
    if (whence == AVSEEK_SIZE)
        return static_cast<int64_t>(p->file_size);
    int64_t target = 0;
    const int base = whence & ~AVSEEK_FORCE;
    if (base == SEEK_SET)
        target = offset;
    else if (base == SEEK_CUR)
        target = static_cast<int64_t>(p->file_pos) + offset;
    else if (base == SEEK_END)
        target = static_cast<int64_t>(p->file_size) + offset;
    else
        return AVERROR(EINVAL);
    if (target < 0 || static_cast<uint64_t>(target) > p->file_size)
        return AVERROR(EINVAL);
    p->file_pos = static_cast<uint64_t>(target);
    return target;
}

void close_stream(sl_sfd_player* p) {
    if (!p)
        return;
    if (p->sws) {
        sws_freeContext(p->sws);
        p->sws = nullptr;
    }
    p->sws_in_w = p->sws_in_h = p->sws_out_w = p->sws_out_h = 0;
    p->sws_in_fmt = -1;
    p->sws_out_fmt = -1;
    if (p->packet)
        av_packet_free(&p->packet);
    if (p->frame)
        av_frame_free(&p->frame);
    if (p->codec)
        avcodec_free_context(&p->codec);
    if (p->fmt) {
        avformat_close_input(&p->fmt);
    }
    if (p->avio) {
        av_freep(&p->avio->buffer);
        avio_context_free(&p->avio);
    }
    if (p->file.id) {
        sl_fs_close(p->file);
        p->file = {0};
    }
    p->file_size = 0;
    p->file_pos = 0;
    p->video_stream = -1;
    p->draining = false;
}

bool open_stream(sl_sfd_player* p, const char* vfs_path) {
    av_log_set_level(AV_LOG_ERROR);
    close_stream(p);
    if (!vfs_path || !*vfs_path)
        return false;
    if (sl_fs_open(vfs_path, 0, &p->file) != SL_OK) {
        SL_WARN("sfd", "cannot open '%s' from package VFS", vfs_path);
        return false;
    }
    if (sl_fs_size(p->file, &p->file_size) != SL_OK || p->file_size == 0) {
        SL_WARN("sfd", "empty or unreadable size for '%s'", vfs_path);
        close_stream(p);
        return false;
    }
    p->file_pos = 0;
    auto* avio_buf = static_cast<uint8_t*>(av_malloc(avio_buffer_size));
    if (!avio_buf) {
        close_stream(p);
        return false;
    }
    p->avio = avio_alloc_context(avio_buf, avio_buffer_size, 0, p, vfs_read, nullptr, vfs_seek);
    if (!p->avio) {
        av_free(avio_buf);
        close_stream(p);
        return false;
    }
    p->fmt = avformat_alloc_context();
    if (!p->fmt) {
        close_stream(p);
        return false;
    }
    p->fmt->pb = p->avio;
    p->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    int av_err = avformat_open_input(&p->fmt, vfs_path, nullptr, nullptr);
    if (av_err < 0) {
        p->fmt = nullptr; // avformat_open_input frees fmt on failure
        close_stream(p);
        SL_WARN("sfd", "cannot demux '%s' as Sofdec stream (err=%d)", vfs_path, av_err);
        return false;
    }
    av_err = avformat_find_stream_info(p->fmt, nullptr);
    if (av_err < 0) {
        SL_WARN("sfd", "avformat_find_stream_info failed for '%s' (err=%d)", vfs_path, av_err);
        close_stream(p);
        return false;
    }
    int best = av_find_best_stream(p->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (best < 0) {
        SL_WARN("sfd", "no video stream in '%s' (streams=%u, err=%d)", vfs_path, p->fmt->nb_streams, best);
        close_stream(p);
        return false;
    }
    p->video_stream = best;
    AVStream* st = p->fmt->streams[best];
    const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec) {
        SL_WARN("sfd", "no decoder for codec %d in '%s'", static_cast<int>(st->codecpar->codec_id), vfs_path);
        close_stream(p);
        return false;
    }
    p->codec = avcodec_alloc_context3(dec);
    if (!p->codec || avcodec_parameters_to_context(p->codec, st->codecpar) < 0 ||
        avcodec_open2(p->codec, dec, nullptr) < 0) {
        SL_WARN("sfd", "failed to open video decoder for '%s'", vfs_path);
        close_stream(p);
        return false;
    }
    p->frame = av_frame_alloc();
    p->packet = av_packet_alloc();
    if (!p->frame || !p->packet) {
        close_stream(p);
        return false;
    }
    p->width = st->codecpar->width > 0 ? static_cast<uint32_t>(st->codecpar->width) : 0u;
    p->height = st->codecpar->height > 0 ? static_cast<uint32_t>(st->codecpar->height) : 0u;
    if (st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0)
        p->fps = static_cast<float>(av_q2d(st->avg_frame_rate));
    else if (st->r_frame_rate.num > 0 && st->r_frame_rate.den > 0)
        p->fps = static_cast<float>(av_q2d(st->r_frame_rate));
    else
        p->fps = 29.97f;
    p->draining = false;
    return true;
}

bool ensure_open(sl_sfd_player* p) {
    while (!p->codec) {
        if (p->next_index >= p->queue.size()) {
            p->ended = true;
            return false;
        }
        const char* path = p->queue[p->next_index++].c_str();
        if (open_stream(p, path)) {
            p->ended = false;
            return true;
        }
    }
    return true;
}

sl_result decode_next_ffmpeg(sl_sfd_player* player, void* dst_out, AVPixelFormat out_fmt, uint32_t bpp,
                             uint32_t out_width, uint32_t out_height, uint32_t* width_out, uint32_t* height_out,
                             int32_t* ended_out) {
    for (;;) {
        if (!ensure_open(player)) {
            if (width_out)
                *width_out = player->width;
            if (height_out)
                *height_out = player->height;
            if (ended_out)
                *ended_out = 1;
            return SL_OK;
        }
        const int r = avcodec_receive_frame(player->codec, player->frame);
        if (r == 0) {
            const uint32_t fw = static_cast<uint32_t>(player->frame->width);
            const uint32_t fh = static_cast<uint32_t>(player->frame->height);
            player->width = fw;
            player->height = fh;
            const uint32_t tw = out_width ? out_width : fw;
            const uint32_t th = out_height ? out_height : fh;
            if (width_out)
                *width_out = tw;
            if (height_out)
                *height_out = th;
            if (dst_out && tw > 0 && th > 0) {
                if (!player->sws || player->sws_in_w != fw || player->sws_in_h != fh ||
                    player->sws_in_fmt != player->frame->format || player->sws_out_w != tw || player->sws_out_h != th ||
                    player->sws_out_fmt != static_cast<int>(out_fmt)) {
                    if (player->sws)
                        sws_freeContext(player->sws);
                    player->sws = sws_getContext(
                        static_cast<int>(fw), static_cast<int>(fh), static_cast<AVPixelFormat>(player->frame->format),
                        static_cast<int>(tw), static_cast<int>(th), out_fmt, SWS_BILINEAR, nullptr, nullptr, nullptr);
                    player->sws_in_w = fw;
                    player->sws_in_h = fh;
                    player->sws_in_fmt = player->frame->format;
                    player->sws_out_w = tw;
                    player->sws_out_h = th;
                    player->sws_out_fmt = static_cast<int>(out_fmt);
                }
                if (!player->sws)
                    return SL_ERROR_OUT_OF_MEMORY;
                uint8_t* dst_data[4] = {static_cast<uint8_t*>(dst_out), nullptr, nullptr, nullptr};
                int dst_linesize[4] = {static_cast<int>(tw * bpp), 0, 0, 0};
                sws_scale(player->sws, player->frame->data, player->frame->linesize, 0, static_cast<int>(fh), dst_data,
                          dst_linesize);
            }
            av_frame_unref(player->frame);
            return SL_OK;
        }
        if (r == AVERROR_EOF || r != AVERROR(EAGAIN) || player->draining) {
            close_stream(player);
            continue;
        }
        for (;;) {
            const int rd = av_read_frame(player->fmt, player->packet);
            if (rd < 0) {
                player->draining = true;
                avcodec_send_packet(player->codec, nullptr);
                break;
            }
            if (player->packet->stream_index != player->video_stream) {
                av_packet_unref(player->packet);
                continue;
            }
            avcodec_send_packet(player->codec, player->packet);
            av_packet_unref(player->packet);
            break;
        }
    }
}
#else
void close_stream(sl_sfd_player* p) {
    if (!p)
        return;
    p->mpeg1.close();
    p->stream_open = false;
    if (p->file.id) {
        sl_fs_close(p->file);
        p->file = {0};
    }
    p->file_size = 0;
}

bool open_stream(sl_sfd_player* p, const char* vfs_path) {
    close_stream(p);
    if (!vfs_path || !*vfs_path)
        return false;
    if (sl_fs_open(vfs_path, 0, &p->file) != SL_OK) {
        SL_WARN("sfd", "cannot open '%s' from package VFS", vfs_path);
        return false;
    }
    if (sl_fs_size(p->file, &p->file_size) != SL_OK || p->file_size == 0) {
        SL_WARN("sfd", "empty or unreadable size for '%s'", vfs_path);
        close_stream(p);
        return false;
    }
    if (!p->mpeg1.open_vfs(p->file, p->file_size)) {
        SL_WARN("sfd", "cannot parse MPEG-1 Sofdec stream '%s'", vfs_path);
        close_stream(p);
        return false;
    }
    p->width = p->mpeg1.width();
    p->height = p->mpeg1.height();
    p->fps = p->mpeg1.fps();
    p->stream_open = true;
    return true;
}

bool ensure_open(sl_sfd_player* p) {
    while (!p->stream_open) {
        if (p->next_index >= p->queue.size()) {
            p->ended = true;
            return false;
        }
        const char* path = p->queue[p->next_index++].c_str();
        if (open_stream(p, path)) {
            p->ended = false;
            return true;
        }
    }
    return true;
}

sl_result decode_next_builtin(sl_sfd_player* player, uint8_t* rgba_out, uint16_t* rgb565_out, uint32_t out_width,
                              uint32_t out_height, uint32_t* width_out, uint32_t* height_out, int32_t* ended_out) {
    for (;;) {
        if (!ensure_open(player)) {
            if (width_out)
                *width_out = player->width;
            if (height_out)
                *height_out = player->height;
            if (ended_out)
                *ended_out = 1;
            return SL_OK;
        }
        const sonar::sfd::detail::PlaneFrame* frame = player->mpeg1.next_frame();
        if (!frame) {
            close_stream(player);
            continue;
        }
        const uint32_t fw = player->mpeg1.width();
        const uint32_t fh = player->mpeg1.height();
        player->width = fw;
        player->height = fh;
        const uint32_t tw = out_width ? out_width : fw;
        const uint32_t th = out_height ? out_height : fh;
        if (width_out)
            *width_out = tw;
        if (height_out)
            *height_out = th;
        if (tw > 0 && th > 0) {
            if (rgba_out)
                sonar::sfd::Mpeg1Decoder::yuv_to_rgba8(*frame, fw, fh, player->mpeg1.mb_width(), rgba_out, tw, th);
            else if (rgb565_out)
                sonar::sfd::Mpeg1Decoder::yuv_to_rgb565(*frame, fw, fh, player->mpeg1.mb_width(), rgb565_out, tw, th);
        }
        return SL_OK;
    }
}
#endif

} // namespace

sl_sfd_player* sl_sfd_open(const char* vfs_path) {
    auto* p = sonar::mem_new<sl_sfd_player>();
    if (!p)
        return nullptr;
    if (vfs_path && *vfs_path) {
        if (sl_sfd_queue(p, vfs_path) != SL_OK || !ensure_open(p)) {
            sl_sfd_close(p);
            return nullptr;
        }
    }
    return p;
}

sl_result sl_sfd_queue(sl_sfd_player* player, const char* vfs_path) {
    if (!player || !vfs_path || !*vfs_path)
        return SL_ERROR_INVALID_ARGUMENT;
    sonar::String s;
    if (!s.assign(vfs_path) || !player->queue.push_back(std::move(s)))
        return SL_ERROR_OUT_OF_MEMORY;
    player->ended = false;
    return SL_OK;
}

sl_result sl_sfd_next_frame(sl_sfd_player* player, uint8_t* rgba_out, uint32_t out_width, uint32_t out_height,
                            uint32_t* width_out, uint32_t* height_out, int32_t* ended_out) {
    if (!player)
        return SL_ERROR_INVALID_ARGUMENT;
    if (ended_out)
        *ended_out = 0;
#if defined(SONAR_SFD_FFMPEG) && SONAR_SFD_FFMPEG
    return decode_next_ffmpeg(player, rgba_out, AV_PIX_FMT_RGBA, 4u, out_width, out_height, width_out, height_out,
                              ended_out);
#else
    return decode_next_builtin(player, rgba_out, nullptr, out_width, out_height, width_out, height_out, ended_out);
#endif
}

sl_result sl_sfd_next_frame_rgb565(sl_sfd_player* player, uint16_t* rgb565_out, uint32_t out_width, uint32_t out_height,
                                   uint32_t* width_out, uint32_t* height_out, int32_t* ended_out) {
    if (!player)
        return SL_ERROR_INVALID_ARGUMENT;
    if (ended_out)
        *ended_out = 0;
#if defined(SONAR_SFD_FFMPEG) && SONAR_SFD_FFMPEG
    return decode_next_ffmpeg(player, rgb565_out, AV_PIX_FMT_RGB565LE, 2u, out_width, out_height, width_out, height_out,
                              ended_out);
#else
    return decode_next_builtin(player, nullptr, rgb565_out, out_width, out_height, width_out, height_out, ended_out);
#endif
}

void sl_sfd_info(const sl_sfd_player* player, uint32_t* width_out, uint32_t* height_out, float* fps_out) {
    if (!player)
        return;
    if (width_out)
        *width_out = player->width;
    if (height_out)
        *height_out = player->height;
    if (fps_out)
        *fps_out = player->fps;
}

void sl_sfd_close(sl_sfd_player* player) {
    if (!player)
        return;
    close_stream(player);
    sonar::mem_delete(player);
}
