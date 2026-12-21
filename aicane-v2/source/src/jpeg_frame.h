// MJPEG support without OpenCV's optional GDAL/OpenEXR codec dependency tree.
#pragma once
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
extern "C" {
#include <jpeglib.h>
}

namespace jpeg_frame {
struct Error { jpeg_error_mgr manager{}; std::jmp_buf jump; };
inline void failed(j_common_ptr info) {
    auto* error = reinterpret_cast<Error*>(info->err);
    std::longjmp(error->jump, 1);
}
struct Decoder {
    jpeg_decompress_struct info{};
    Error error;
    unsigned char* pixels = nullptr;
    ~Decoder() { if (info.mem) jpeg_destroy_decompress(&info); std::free(pixels); }
};
inline cv::Mat decode(const void* bytes, size_t size) {
    const auto state = std::make_unique<Decoder>();
    state->info.err = jpeg_std_error(&state->error.manager);
    state->error.manager.error_exit = failed;
    // libjpeg longjmp crosses only POD locals. Mutable state lives on the heap.
    if (setjmp(state->error.jump)) return {};
    jpeg_create_decompress(&state->info);
    jpeg_mem_src(&state->info, static_cast<const unsigned char*>(bytes), size);
    if (jpeg_read_header(&state->info, TRUE) != JPEG_HEADER_OK) return {};
    state->info.out_color_space = JCS_RGB;
    jpeg_start_decompress(&state->info);
    const unsigned width = state->info.output_width, height = state->info.output_height;
    if (!width || !height || width > 4096 || height > 4096 || state->info.output_components != 3) return {};
    state->pixels = static_cast<unsigned char*>(std::malloc(static_cast<size_t>(width) * height * 3));
    if (!state->pixels) return {};
    while (state->info.output_scanline < height) {
        JSAMPROW row = state->pixels + static_cast<size_t>(state->info.output_scanline) * width * 3;
        if (jpeg_read_scanlines(&state->info, &row, 1) != 1) return {};
    }
    jpeg_finish_decompress(&state->info);
    cv::Mat bgr;
    cv::cvtColor(cv::Mat(height, width, CV_8UC3, state->pixels), bgr, cv::COLOR_RGB2BGR);
    return bgr;
}
struct Encoder {
    jpeg_compress_struct info{};
    Error error;
    FILE* file = nullptr;
    ~Encoder() { if (info.mem) jpeg_destroy_compress(&info); if (file) std::fclose(file); }
};
inline bool save(const std::string& path, const cv::Mat& bgr) {
    if (bgr.empty() || bgr.type() != CV_8UC3) return false;
    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    const auto state = std::make_unique<Encoder>();
    state->file = std::fopen(path.c_str(), "wb");
    if (!state->file) return false;
    state->info.err = jpeg_std_error(&state->error.manager);
    state->error.manager.error_exit = failed;
    if (setjmp(state->error.jump)) return false;
    jpeg_create_compress(&state->info);
    jpeg_stdio_dest(&state->info, state->file);
    state->info.image_width = rgb.cols; state->info.image_height = rgb.rows;
    state->info.input_components = 3; state->info.in_color_space = JCS_RGB;
    jpeg_set_defaults(&state->info); jpeg_set_quality(&state->info, 90, TRUE);
    jpeg_start_compress(&state->info, TRUE);
    while (state->info.next_scanline < state->info.image_height) {
        JSAMPROW row = rgb.ptr(state->info.next_scanline);
        if (jpeg_write_scanlines(&state->info, &row, 1) != 1) return false;
    }
    jpeg_finish_compress(&state->info);
    return std::fflush(state->file) == 0;
}
} // namespace jpeg_frame
