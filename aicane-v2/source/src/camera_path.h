#pragma once
#include <filesystem>
#include <fstream>
#include <string>
#include <stdexcept>

// Select the same Arducam primary stream even if the kernel renumbers video nodes.
// A custom device path is an explicit override, including /dev/v4l/by-id links.
inline std::string camera_path(const std::string& configured,
                              const std::filesystem::path& root="/sys/class/video4linux") {
    namespace fs=std::filesystem;
    if (configured!="/dev/video0") return configured;
    const auto read=[](const fs::path& path) {
        std::ifstream f(path);
        std::string v;
        f>>v;
        return v;
    };
    std::string choice;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root,ec)) {
        const auto name=entry.path().filename().string();
        if (name.rfind("video",0)!=0 || name.size()<6 ||
            name.find_first_not_of("0123456789",5)!=std::string::npos ||
            read(entry.path()/"index")!="0") continue;
        auto node=fs::canonical(entry.path(),ec);
        if (ec) continue;
        for (int i=0;i<8 && node.has_parent_path() && node!=node.root_path();++i,node=node.parent_path()) {
            const auto vendor=read(node/"idVendor");
            if (vendor.empty()) continue;
            if (vendor=="0c45" && read(node/"idProduct")=="0261") {
                if (!choice.empty()) throw std::runtime_error("multiple Arducam cameras: set camera_device explicitly");
                choice="/dev/"+name;
            }
            break;
        }
    }
    if (choice.empty()) throw std::runtime_error("Arducam 0c45:0261 missing; inspect USB and video nodes");
    return choice;
}
