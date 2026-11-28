#include "config/config_loader.hpp"
#include "config/Parser.h"
#include "common/logger.hpp"
#include <fstream>
#include <filesystem>
#include <stdexcept>

namespace {
    void create_default_server_config(const std::string& path) {
        std::ofstream out(path);
        out << "DEVICE /dev/video0\n";
        out << "CAMERA_FPS 30\n";
        out << "START_PRESET_INDEX 1\n";
        out << "MIN_PRESET_INDEX 0\n";
        out << "CLIENT_IP 127.0.0.1\n";
        out << "CLIENT_VIDEO_PORT 12345\n";
        out << "SERVER_STATS_PORT 12346\n";
        out << "RECORD_PATH recordings\n";
        out << "RECORD_PRESET_INDEX 1\n";
        LOG_WARN("Created default server config: " + path);
    }

    void create_default_client_config(const std::string& path) {
        std::ofstream out(path);
        out << "SERVER_IP 127.0.0.1\n";
        out << "SERVER_STATS_PORT 12346\n";
        out << "CLIENT_VIDEO_PORT 12345\n";
        out << "WINDOW_WIDTH 640\n";
        out << "WINDOW_HEIGHT 480\n";
        LOG_WARN("Created default client config: " + path);
    }
}

ServerConfig load_server_config(const std::string& path) {
    if (!std::filesystem::exists(path)) {
        create_default_server_config(path);
    }

    const std::string keys[] = {
        "DEVICE", "CAMERA_FPS", "START_PRESET_INDEX", "MIN_PRESET_INDEX",
        "CLIENT_IP", "CLIENT_VIDEO_PORT", "SERVER_STATS_PORT",
        "RECORD_PATH", "RECORD_PRESET_INDEX"
    };
    Parser p = Parser::make(keys, 9, path);
    ServerConfig cfg;

    auto d = p.output(0);
    if (d.tipe_of_value != 0) throw std::invalid_argument("DEVICE must be a string");
    cfg.device = d.string_value;

    auto f = p.output(1);
    if (f.tipe_of_value != 1) throw std::invalid_argument("CAMERA_FPS must be an int");
    cfg.camera_fps = static_cast<int>(f.int_value);

    auto sp = p.output(2);
    if (sp.tipe_of_value != 1) throw std::invalid_argument("START_PRESET_INDEX must be an int");
    cfg.start_preset_index = static_cast<int>(sp.int_value);

    auto mp = p.output(3);
    if (mp.tipe_of_value != 1) throw std::invalid_argument("MIN_PRESET_INDEX must be an int");
    cfg.min_preset_index = static_cast<int>(mp.int_value);

    auto ip = p.output(4);
    if (ip.tipe_of_value != 0) throw std::invalid_argument("CLIENT_IP must be a string");
    cfg.client_ip = ip.string_value;

    auto vp = p.output(5);
    if (vp.tipe_of_value != 1) throw std::invalid_argument("CLIENT_VIDEO_PORT must be an int");
    cfg.client_video_port = static_cast<int>(vp.int_value);

    auto sp2 = p.output(6);
    if (sp2.tipe_of_value != 1) throw std::invalid_argument("SERVER_STATS_PORT must be an int");
    cfg.server_stats_port = static_cast<int>(sp2.int_value);

    auto rp = p.output(7);
    if (rp.tipe_of_value != 0) throw std::invalid_argument("RECORD_PATH must be a string");
    cfg.record_path = rp.string_value;

    auto rpi = p.output(8);
    if (rpi.tipe_of_value != 1) throw std::invalid_argument("RECORD_PRESET_INDEX must be an int");
    cfg.record_preset_index = static_cast<int>(rpi.int_value);

    return cfg;
}

ClientConfig load_client_config(const std::string& path) {
    if (!std::filesystem::exists(path)) {
        create_default_client_config(path);
    }

    const std::string keys[] = {
        "SERVER_IP", "SERVER_STATS_PORT", "CLIENT_VIDEO_PORT",
        "WINDOW_WIDTH", "WINDOW_HEIGHT"
    };
    Parser p = Parser::make(keys, 5, path);
    ClientConfig cfg;

    auto ip = p.output(0);
    if (ip.tipe_of_value != 0) throw std::invalid_argument("SERVER_IP must be a string");
    cfg.server_ip = ip.string_value;

    auto sp = p.output(1);
    if (sp.tipe_of_value != 1) throw std::invalid_argument("SERVER_STATS_PORT must be an int");
    cfg.server_stats_port = static_cast<int>(sp.int_value);

    auto vp = p.output(2);
    if (vp.tipe_of_value != 1) throw std::invalid_argument("CLIENT_VIDEO_PORT must be an int");
    cfg.client_video_port = static_cast<int>(vp.int_value);

    auto ww = p.output(3);
    if (ww.tipe_of_value != 1) throw std::invalid_argument("WINDOW_WIDTH must be an int");
    cfg.window_width = static_cast<int>(ww.int_value);

    auto wh = p.output(4);
    if (wh.tipe_of_value != 1) throw std::invalid_argument("WINDOW_HEIGHT must be an int");
    cfg.window_height = static_cast<int>(wh.int_value);

    return cfg;
}