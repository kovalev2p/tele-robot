#pragma once
#include <string>

struct ServerConfig {
    std::string device;
    int camera_fps;
    int start_preset_index;
    int min_preset_index;
    std::string client_ip;
    int client_video_port;
    int server_stats_port;
};

struct ClientConfig {
    std::string server_ip;
    int server_stats_port;
    int client_video_port;
    int window_width;
    int window_height;
};

ServerConfig load_server_config(const std::string& path = "server.conf");
ClientConfig load_client_config(const std::string& path = "client.conf");