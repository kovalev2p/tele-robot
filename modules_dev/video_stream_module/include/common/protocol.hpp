#pragma once
#include <cstdint>
#include <vector>

// Заголовок фрагмента
struct FragmentHeader {
    uint32_t frame_id;
    uint16_t frag_num;
    uint16_t total_frags;
    // Можно добавить флаги
};

// Размер полезной нагрузки фрагмента (макс. 1400 байт для избежания IP-фрагментации)
constexpr size_t MAX_PAYLOAD_SIZE = 1400;

// Функции для сериализации/десериализации (без выравнивания)
inline void serializeHeader(const FragmentHeader& hdr, uint8_t* buffer) {
    uint32_t frame_id = hdr.frame_id;
    uint16_t frag_num = hdr.frag_num;
    uint16_t total_frags = hdr.total_frags;
    // в сетевом порядке байт (big-endian) для переносимости
    buffer[0] = (frame_id >> 24) & 0xFF;
    buffer[1] = (frame_id >> 16) & 0xFF;
    buffer[2] = (frame_id >> 8) & 0xFF;
    buffer[3] = frame_id & 0xFF;
    buffer[4] = (frag_num >> 8) & 0xFF;
    buffer[5] = frag_num & 0xFF;
    buffer[6] = (total_frags >> 8) & 0xFF;
    buffer[7] = total_frags & 0xFF;
}

inline void deserializeHeader(const uint8_t* buffer, FragmentHeader& hdr) {
    hdr.frame_id = (static_cast<uint32_t>(buffer[0]) << 24) |
                   (static_cast<uint32_t>(buffer[1]) << 16) |
                   (static_cast<uint32_t>(buffer[2]) << 8) |
                   static_cast<uint32_t>(buffer[3]);
    hdr.frag_num = (static_cast<uint16_t>(buffer[4]) << 8) | buffer[5];
    hdr.total_frags = (static_cast<uint16_t>(buffer[6]) << 8) | buffer[7];
}
