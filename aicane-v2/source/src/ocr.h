// PaddleOCR Korean models on ONNX Runtime: PP-OCRv3 multilingual detector and
// PP-OCRv5 Korean mobile recognizer (weights stored as int8, see release.sh).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

struct OcrLine {
    std::string text;
    float confidence;
};

struct OcrResult {
    std::string text;       // lines joined with spaces
    double confidence = 0;  // average over lines
    std::vector<OcrLine> lines;
};

class Ocr {
public:
    Ocr();  // loads the models, which takes a while; throws if they are missing
    ~Ocr();
    OcrResult recognize(const cv::Mat& bgr);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
