#include "../core/core_internal.h"

namespace pet {

Bytes Bytes::take(size_t n) {
    require(n <= size, "truncated petpack payload");
    Bytes part{data, n};
    data += n;
    size -= n;
    return part;
}

// Payload views borrow the file buffer. The v1 wire order is little endian (x64).
std::vector<Chunk> read_chunks(Bytes file) {
    require(std::memcmp(file.take(4).data, "PTPK", 4) == 0, "bad petpack magic");
    require(file.read<uint16_t>() == 1, "unsupported petpack version");
    file.take(2); // flags
    const auto count = file.read<uint32_t>();
    require(count <= file.size / 8, "invalid petpack chunk count");
    std::vector<Chunk> chunks;
    chunks.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        Chunk chunk;
        std::memcpy(chunk.tag, file.take(4).data, 4);
        const auto size = file.read<uint32_t>();
        chunk.payload = file.take(size);
        const Bytes padding = file.take((4 - size % 4) % 4);
        for (size_t j = 0; j < padding.size; ++j)
            require(padding.data[j] == 0, "nonzero chunk padding");
        chunks.push_back(chunk);
    }
    require(file.size == 0, "trailing bytes after petpack chunks");
    return chunks;
}

} // namespace pet
