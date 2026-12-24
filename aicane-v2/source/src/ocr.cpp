#include "ocr.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <sstream>
#include <stdexcept>

#include <onnxruntime_cxx_api.h>
#include <opencv2/imgproc.hpp>

#include "config.h"

namespace {

// PaddleOCR 2.7 defaults, apart from the side limit in config.h.
constexpr float DET_THRESHOLD = 0.3f;
constexpr float DET_BOX_THRESHOLD = 0.6f;
constexpr float DET_UNCLIP_RATIO = 1.5f;
constexpr int DET_MIN_SIZE = 3;
constexpr int DET_MAX_CANDIDATES = 1000;
constexpr int REC_HEIGHT = 48;
constexpr int REC_MIN_WIDTH = 320;
constexpr int REC_MAX_WIDTH = 3200;

using Quad = std::array<cv::Point2f, 4>;  // top-left, top-right, bottom-right, bottom-left

Ort::SessionOptions session_options() {
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(cfg::OCR_THREADS);
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    options.AddConfigEntry("session.intra_op.allow_spinning", "0");  // save CPU between frames
    return options;
}

struct Model {
    Ort::Session session;
    std::string input, output;

    Model(Ort::Env& env, const char* path) : session(env, path, session_options()) {
        Ort::AllocatorWithDefaultOptions allocator;
        input = session.GetInputNameAllocated(0, allocator).get();
        output = session.GetOutputNameAllocated(0, allocator).get();
    }

    // image: CV_32FC3, already normalized. Runs it as 1x3xHxW.
    Ort::Value run(const cv::Mat& image) {
        std::vector<float> chw(image.total() * 3);
        for (int c = 0; c < 3; ++c) {
            cv::Mat plane(image.rows, image.cols, CV_32F, chw.data() + image.total() * c);
            cv::extractChannel(image, plane, c);
        }
        const std::array<int64_t, 4> shape{1, 3, image.rows, image.cols};
        const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value tensor = Ort::Value::CreateTensor<float>(memory, chw.data(), chw.size(),
                                                            shape.data(), shape.size());
        const char* in[] = {input.c_str()};
        const char* out[] = {output.c_str()};
        return std::move(session.Run(Ort::RunOptions{nullptr}, in, &tensor, 1, out, 1)[0]);
    }
};

// Models live in "models" next to the program (or one folder up, for a build folder).
std::string model_path(const char* name) {
    const auto dir = std::filesystem::read_symlink("/proc/self/exe").parent_path();
    for (const auto& folder : {dir / "models", dir.parent_path() / "models"})
        if (std::filesystem::exists(folder / name)) return (folder / name).string();
    throw std::runtime_error(std::string("OCR model not found: models/") + name);
}

Quad order_points(std::array<cv::Point2f, 4> p) {
    std::sort(p.begin(), p.end(), [](const auto& a, const auto& b) { return a.x < b.x; });
    if (p[0].y > p[1].y) std::swap(p[0], p[1]);
    if (p[2].y > p[3].y) std::swap(p[2], p[3]);
    return {p[0], p[2], p[3], p[1]};
}

Quad corners(const cv::RotatedRect& rect) {
    std::array<cv::Point2f, 4> points;
    rect.points(points.data());
    return order_points(points);
}

// The detector marks a shrunken core of the text, so grow it back. Whole-pixel
// rounding matches pyclipper in PaddleOCR and matters for very small text.
cv::RotatedRect grow(const cv::RotatedRect& rect) {
    const float distance =
        rect.size.area() * DET_UNCLIP_RATIO / (2 * (rect.size.width + rect.size.height));
    std::vector<cv::Point> outline;
    for (const auto& corner : corners(rect))
        for (int degrees = 0; degrees < 360; degrees += 5) {
            const double angle = degrees * CV_PI / 180;
            outline.emplace_back(cvRound(std::trunc(corner.x) + distance * std::cos(angle)),
                                 cvRound(std::trunc(corner.y) + distance * std::sin(angle)));
        }
    return cv::minAreaRect(outline);
}

// Mean detection score inside the box.
float box_score(const cv::Mat& prob, const Quad& quad) {
    const std::vector<cv::Point2f> points(quad.begin(), quad.end());
    const cv::Rect bounds =
        cv::boundingRect(points) & cv::Rect(0, 0, prob.cols, prob.rows);
    if (bounds.empty()) return 0;

    std::vector<cv::Point> local;
    for (const auto& p : points)
        local.emplace_back(static_cast<int>(p.x) - bounds.x, static_cast<int>(p.y) - bounds.y);
    cv::Mat mask = cv::Mat::zeros(bounds.size(), CV_8U);
    cv::fillPoly(mask, std::vector<std::vector<cv::Point>>{local}, 1);
    return static_cast<float>(cv::mean(prob(bounds), mask)[0]);
}

// Cuts a tilted text line out of the image and straightens it.
cv::Mat crop(const cv::Mat& image, const Quad& q) {
    const int width = std::max(1, static_cast<int>(std::max(cv::norm(q[0] - q[1]), cv::norm(q[2] - q[3]))));
    const int height = std::max(1, static_cast<int>(std::max(cv::norm(q[0] - q[3]), cv::norm(q[1] - q[2]))));
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    const Quad target{cv::Point2f{0, 0}, {w, 0}, {w, h}, {0, h}};

    cv::Mat out;
    cv::warpPerspective(image, out, cv::getPerspectiveTransform(q.data(), target.data()),
                        {width, height}, cv::INTER_CUBIC, cv::BORDER_REPLICATE);
    if (height >= width * 1.5) cv::rotate(out, out, cv::ROTATE_90_COUNTERCLOCKWISE);
    return out;
}

}  // namespace

struct Ocr::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_ERROR, "aicane"};
    Model det{env, model_path("det.onnx").c_str()};
    Model rec{env, model_path("rec_korean.onnx").c_str()};
    std::vector<std::string> alphabet{""};  // index 0 is the CTC blank

    Impl() {
        // The character list is stored inside the recognizer model.
        Ort::AllocatorWithDefaultOptions allocator;
        auto metadata = rec.session.GetModelMetadata();
        const auto characters = metadata.LookupCustomMetadataMapAllocated("character", allocator);
        if (!characters) throw std::runtime_error("recognizer model has no character list");

        std::istringstream stream(characters.get());
        for (std::string line; std::getline(stream, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            alphabet.push_back(line);
        }
        alphabet.push_back(" ");
    }

    std::vector<Quad> detect(const cv::Mat& bgr) {
        const float scale =
            std::min(1.0f, static_cast<float>(cfg::OCR_DET_LIMIT) / std::max(bgr.rows, bgr.cols));
        const auto snap = [&](int side) {
            return std::max(32, static_cast<int>(std::lround(side * scale / 32)) * 32);
        };
        cv::Mat input;
        cv::resize(bgr, input, {snap(bgr.cols), snap(bgr.rows)});
        input.convertTo(input, CV_32FC3, 1 / 255.0);
        cv::subtract(input, cv::Scalar(0.485, 0.456, 0.406), input);
        cv::divide(input, cv::Scalar(0.229, 0.224, 0.225), input);

        Ort::Value output = det.run(input);
        const auto shape = output.GetTensorTypeAndShapeInfo().GetShape();  // 1x1xHxW
        if (shape.size() != 4 || shape[0] != 1 || shape[1] != 1 ||
            shape[2] < 1 || shape[3] < 1 || shape[2] > 4096 || shape[3] > 4096 ||
            output.GetTensorTypeAndShapeInfo().GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
            throw std::runtime_error("unexpected detector tensor shape/type");
        const cv::Mat prob(static_cast<int>(shape[2]), static_cast<int>(shape[3]), CV_32F,
                           output.GetTensorMutableData<float>());
        const cv::Mat bitmap = prob > DET_THRESHOLD;

        std::vector<std::vector<cv::Point>> contours;
        cv::findContours(bitmap, contours, cv::RETR_LIST, cv::CHAIN_APPROX_SIMPLE);
        if (contours.size() > DET_MAX_CANDIDATES) contours.resize(DET_MAX_CANDIDATES);

        const float sx = static_cast<float>(bgr.cols) / prob.cols;
        const float sy = static_cast<float>(bgr.rows) / prob.rows;
        std::vector<Quad> boxes;

        for (const auto& contour : contours) {
            cv::RotatedRect rect = cv::minAreaRect(contour);
            if (std::min(rect.size.width, rect.size.height) < DET_MIN_SIZE) continue;
            if (box_score(prob, corners(rect)) < DET_BOX_THRESHOLD) continue;

            Quad quad = corners(grow(rect));
            for (auto& p : quad) {
                p.x = std::clamp(std::round(p.x * sx), 0.0f, static_cast<float>(bgr.cols - 1));
                p.y = std::clamp(std::round(p.y * sy), 0.0f, static_cast<float>(bgr.rows - 1));
            }
            if (cv::norm(quad[0] - quad[1]) > DET_MIN_SIZE && cv::norm(quad[0] - quad[3]) > DET_MIN_SIZE)
                boxes.push_back(quad);
        }

        // Reading order: top to bottom, then left to right within a row.
        std::sort(boxes.begin(), boxes.end(), [](const Quad& a, const Quad& b) {
            return a[0].y != b[0].y ? a[0].y < b[0].y : a[0].x < b[0].x;
        });
        for (size_t i = 1; i < boxes.size(); ++i)
            for (size_t j = i; j > 0 && std::abs(boxes[j][0].y - boxes[j - 1][0].y) < 10 &&
                               boxes[j][0].x < boxes[j - 1][0].x; --j)
                std::swap(boxes[j], boxes[j - 1]);
        return boxes;
    }

    OcrLine read_line(const cv::Mat& line) {
        const int width = std::clamp(
            static_cast<int>(std::ceil(static_cast<float>(REC_HEIGHT) * line.cols / line.rows)), 1,
            REC_MAX_WIDTH);
        cv::Mat resized;
        cv::resize(line, resized, {width, REC_HEIGHT});
        resized.convertTo(resized, CV_32FC3, 2 / 255.0, -1);
        cv::Mat input = cv::Mat::zeros(REC_HEIGHT, std::max(width, REC_MIN_WIDTH), CV_32FC3);
        resized.copyTo(input(cv::Rect(0, 0, width, REC_HEIGHT)));

        Ort::Value output = rec.run(input);
        const auto shape = output.GetTensorTypeAndShapeInfo().GetShape();  // 1 x steps x classes
        if (shape.size() != 3 || shape[0] != 1 || shape[1] < 1 || shape[2] < 1 ||
            output.GetTensorTypeAndShapeInfo().GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
            throw std::runtime_error("unexpected recognizer tensor shape/type");
        const auto classes = static_cast<size_t>(shape[2]);
        if (classes != alphabet.size()) throw std::runtime_error("recognizer alphabet mismatch");

        OcrLine result{"", 0};
        const float* scores = output.GetTensorData<float>();
        size_t previous = 0;
        int count = 0;
        for (int64_t step = 0; step < shape[1]; ++step, scores += classes) {
            const auto best = static_cast<size_t>(std::max_element(scores, scores + classes) - scores);
            if (best != 0 && best != previous) {
                result.text += alphabet[best];
                result.confidence += scores[best];
                ++count;
            }
            previous = best;
        }
        if (count) result.confidence /= static_cast<float>(count);
        return result;
    }
};

Ocr::Ocr() : impl_(std::make_unique<Impl>()) {}
Ocr::~Ocr() = default;

OcrResult Ocr::recognize(const cv::Mat& bgr) {
    OcrResult result;
    if (bgr.empty()) return result;

    // Sample a small luminance plane. Apply a bounded linear stretch only
    // for dim/washed-out, non-flat scenes. One detector pass per frame.
    cv::Mat thumb, gray, adjusted;
    cv::resize(bgr,thumb,{96,72},0,0,cv::INTER_AREA);
    cv::cvtColor(thumb,gray,cv::COLOR_BGR2GRAY);
    cv::Scalar mean,sd;
    cv::meanStdDev(gray,mean,sd);
    if (sd[0]>=6 && sd[0]<38 && (mean[0]<85 || mean[0]>175)) {
        const double gain=std::min(1.45,38.0/sd[0]);
        const double offset=std::clamp(128.0-mean[0],-40.0,40.0);
        bgr.convertTo(adjusted,-1,gain,offset+mean[0]*(1-gain));
    }
    const cv::Mat& image=adjusted.empty()?bgr:adjusted;
    for (const Quad& quad : impl_->detect(image)) {
        OcrLine line = impl_->read_line(crop(image, quad));
        if (line.text.empty() || line.confidence < cfg::OCR_MIN_CONFIDENCE) continue;
        if (!result.text.empty()) result.text += ' ';
        result.text += line.text;
        result.confidence += line.confidence;
        result.lines.push_back(std::move(line));
    }
    if (!result.lines.empty()) result.confidence /= static_cast<double>(result.lines.size());
    return result;
}
