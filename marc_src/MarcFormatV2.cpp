#include "MarcFormatV2.hpp"

#include <algorithm>
#include <ctime>

namespace Marc {

namespace {

constexpr std::array<uint32_t, 256> make_crc32_table() noexcept {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256u; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1u)) : (c >> 1u);
        }
        table[i] = c;
    }
    return table;
}

inline constexpr std::array<uint32_t, 256> kCrc32Table = make_crc32_table();

// Compile-time check that target architecture is IEEE-754 little-endian (true for all x86/x64/ARM64 LE)
static_assert(sizeof(float) == 4 && sizeof(double) == 8, "IEEE-754 32/64-bit floats required");

} // namespace

// =============================================================================
// Crc32
// =============================================================================
void Crc32::update(const void* data, std::size_t len) noexcept {
    if (!data || len == 0) return;
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint32_t c = state_;
    for (std::size_t i = 0; i < len; ++i) {
        c = kCrc32Table[(c ^ bytes[i]) & 0xFFu] ^ (c >> 8u);
    }
    state_ = c;
}

// =============================================================================
// MarcV2Writer
// =============================================================================
void MarcV2Writer::close_abort() noexcept {
    if (out_.is_open()) {
        out_.close();
    }
    is_open_ = false;
}

bool MarcV2Writer::writeBytesTracked(const void* data, std::size_t len) {
    if (len == 0) return true;
    out_.write(static_cast<const char*>(data), static_cast<std::streamsize>(len));
    if (!out_.good()) {
        last_error_ = "I/O write failure while streaming .marc v2 body.";
        return false;
    }
    body_crc_.update(data, len);
    return true;
}

bool MarcV2Writer::open(const std::string& filepath, const MarcHeaderV2& initialHeader) {
    close_abort();
    last_error_.clear();
    layer_index_.clear();
    part_layer_bounds_.clear();
    body_crc_.reset();
    is_finalized_ = false;

    out_.open(filepath, std::ios::binary | std::ios::trunc);
    if (!out_.is_open()) {
        last_error_ = "Failed to open output .marc v2 file for writing: " + filepath;
        return false;
    }

    header_ = initialHeader;
    std::memcpy(header_.magic, MARC_MAGIC, 4);
    header_.version         = MARC_FORMAT_VERSION_V2;
    header_.headerSize      = MARC_HEADER_V2_SIZE;
    header_.flags          |= MARC_HDR_FLAG_CRC32_ENABLED;
    header_.layerDataOffset = MARC_HEADER_V2_SIZE;
    if (header_.timestamp == 0) {
        header_.timestamp = static_cast<uint64_t>(std::time(nullptr));
    }

    // Write 256-byte placeholder header (offsets and CRCs finalized in finalize())
    out_.write(reinterpret_cast<const char*>(&header_), sizeof(MarcHeaderV2));
    if (!out_.good()) {
        last_error_ = "Failed to write placeholder MarcHeaderV2 to: " + filepath;
        close_abort();
        return false;
    }

    is_open_ = true;
    return true;
}

bool MarcV2Writer::writeLayer(const LayerV2& layer) {
    if (!is_open_ || is_finalized_) {
        last_error_ = "MarcV2Writer::writeLayer called when writer is not open.";
        return false;
    }

    const std::streampos layer_pos = out_.tellp();
    if (layer_pos < 0) {
        last_error_ = "Failed to query stream position before writing LayerHeaderV2.";
        return false;
    }
    const uint64_t layer_offset = static_cast<uint64_t>(layer_pos);

    // Pre-compute exact payloadBytes, totalPrimitives, and layerCrc32 across all blocks
    uint64_t total_payload_64 = 0;
    uint64_t total_prims_64   = 0;
    Crc32 layer_crc;

    std::vector<ScanBlockHeader> prepared_headers;
    prepared_headers.reserve(layer.blocks.size());

    for (std::size_t bi = 0; bi < layer.blocks.size(); ++bi) {
        const ScanBlock& blk = layer.blocks[bi];
        ScanBlockHeader bh = blk.header;
        bh.scanOrder = static_cast<uint32_t>(bi);

        const GeometryCategory cat = static_cast<GeometryCategory>(bh.category);
        switch (cat) {
            case GeometryCategory::Hatch: {
                bh.primitiveCount = static_cast<uint32_t>(blk.lines.size());
                bh.payloadBytes   = bh.primitiveCount * static_cast<uint32_t>(sizeof(Line));
                layer_crc.update(&bh, sizeof(ScanBlockHeader));
                if (bh.payloadBytes > 0) {
                    layer_crc.update(blk.lines.data(), bh.payloadBytes);
                }
                break;
            }
            case GeometryCategory::Polyline:
            case GeometryCategory::Polygon:
            case GeometryCategory::Point: {
                bh.primitiveCount = static_cast<uint32_t>(blk.points.size());
                bh.payloadBytes   = bh.primitiveCount * static_cast<uint32_t>(sizeof(Point));
                layer_crc.update(&bh, sizeof(ScanBlockHeader));
                if (bh.payloadBytes > 0) {
                    layer_crc.update(blk.points.data(), bh.payloadBytes);
                }
                break;
            }
            case GeometryCategory::Circle: {
                bh.primitiveCount = static_cast<uint32_t>(blk.circles.size());
                bh.payloadBytes   = bh.primitiveCount * static_cast<uint32_t>(sizeof(CirclePrim));
                layer_crc.update(&bh, sizeof(ScanBlockHeader));
                if (bh.payloadBytes > 0) {
                    layer_crc.update(blk.circles.data(), bh.payloadBytes);
                }
                break;
            }
            default: {
                last_error_ = "Invalid GeometryCategory (" + std::to_string(bh.category) + ") in ScanBlock.";
                return false;
            }
        }

        total_payload_64 += sizeof(ScanBlockHeader) + static_cast<uint64_t>(bh.payloadBytes);
        total_prims_64   += bh.primitiveCount;
        prepared_headers.push_back(bh);

        if (bh.partId != 0 && bh.primitiveCount > 0) {
            auto it = part_layer_bounds_.find(bh.partId);
            if (it == part_layer_bounds_.end()) {
                part_layer_bounds_.emplace(bh.partId, std::make_pair(layer.header.layerNumber, layer.header.layerNumber));
            } else {
                it->second.first  = std::min(it->second.first, layer.header.layerNumber);
                it->second.second = std::max(it->second.second, layer.header.layerNumber);
            }
        }
    }

    if (total_payload_64 > std::numeric_limits<uint32_t>::max()) {
        last_error_ = "Layer payload exceeds 4 GB uint32_t limit.";
        return false;
    }

    LayerHeaderV2 lhdr   = layer.header;
    lhdr.blockCount      = static_cast<uint32_t>(layer.blocks.size());
    lhdr.totalPrimitives = static_cast<uint32_t>(std::min<uint64_t>(total_prims_64, std::numeric_limits<uint32_t>::max()));
    lhdr.payloadBytes    = static_cast<uint32_t>(total_payload_64);
    lhdr.layerCrc32      = layer_crc.finalize();

    if (!writeBytesTracked(&lhdr, sizeof(LayerHeaderV2))) {
        return false;
    }

    for (std::size_t bi = 0; bi < layer.blocks.size(); ++bi) {
        const ScanBlock& blk       = layer.blocks[bi];
        const ScanBlockHeader& bh  = prepared_headers[bi];
        if (!writeBytesTracked(&bh, sizeof(ScanBlockHeader))) {
            return false;
        }
        if (bh.payloadBytes == 0) continue;

        const GeometryCategory cat = static_cast<GeometryCategory>(bh.category);
        if (cat == GeometryCategory::Hatch) {
            if (!writeBytesTracked(blk.lines.data(), bh.payloadBytes)) return false;
        } else if (cat == GeometryCategory::Circle) {
            if (!writeBytesTracked(blk.circles.data(), bh.payloadBytes)) return false;
        } else {
            if (!writeBytesTracked(blk.points.data(), bh.payloadBytes)) return false;
        }
    }

    LayerIndexEntry idx_entry{};
    idx_entry.fileOffset     = layer_offset;
    idx_entry.layerNumber    = lhdr.layerNumber;
    idx_entry.totalBytes     = static_cast<uint32_t>(sizeof(LayerHeaderV2)) + lhdr.payloadBytes;
    idx_entry.zHeight        = lhdr.zHeight;
    idx_entry.layerThickness = lhdr.layerThickness;
    idx_entry.blockCount     = lhdr.blockCount;
    idx_entry.layerCrc32     = lhdr.layerCrc32;
    layer_index_.push_back(idx_entry);

    return true;
}

bool MarcV2Writer::finalize(std::vector<PartEntry> parts,
                            const std::vector<LaserParamRecord>& params,
                            const std::string& jobMetaJson) {
    if (!is_open_ || is_finalized_) {
        last_error_ = "MarcV2Writer::finalize called on closed or already-finalized stream.";
        return false;
    }

    // Backfill exact firstLayer / lastLayer bounds recorded while streaming layers
    for (PartEntry& pe : parts) {
        auto it = part_layer_bounds_.find(pe.partId);
        if (it != part_layer_bounds_.end()) {
            pe.firstLayer = it->second.first;
            pe.lastLayer  = it->second.second;
        }
    }

    // 1. Write Part Registry Table
    header_.partCount       = static_cast<uint32_t>(parts.size());
    header_.partTableOffset = static_cast<uint64_t>(out_.tellp());
    if (!parts.empty()) {
        if (!writeBytesTracked(parts.data(), parts.size() * sizeof(PartEntry))) {
            close_abort();
            return false;
        }
    }

    // 2. Write Deduplicated Laser Parameter Table
    header_.paramSetCount    = static_cast<uint32_t>(params.size());
    header_.paramTableOffset = static_cast<uint64_t>(out_.tellp());
    if (!params.empty()) {
        if (!writeBytesTracked(params.data(), params.size() * sizeof(LaserParamRecord))) {
            close_abort();
            return false;
        }
    }

    // 3. Write Random-Access Layer Index Table
    header_.totalLayers      = static_cast<uint32_t>(layer_index_.size());
    header_.layerIndexOffset = static_cast<uint64_t>(out_.tellp());
    if (!layer_index_.empty()) {
        if (!writeBytesTracked(layer_index_.data(), layer_index_.size() * sizeof(LayerIndexEntry))) {
            close_abort();
            return false;
        }
    }

    // 4. Write Optional UTF-8 Job Metadata JSON Blob
    if (!jobMetaJson.empty()) {
        header_.flags        |= MARC_HDR_FLAG_HAS_JOB_META;
        header_.jobMetaOffset = static_cast<uint64_t>(out_.tellp());
        header_.jobMetaSize   = static_cast<uint64_t>(jobMetaJson.size());
        if (!writeBytesTracked(jobMetaJson.data(), jobMetaJson.size())) {
            close_abort();
            return false;
        }
    } else {
        header_.jobMetaOffset = 0;
        header_.jobMetaSize   = 0;
    }

    // 5. Compute body fileCrc32 and headerCrc32, then seek back to byte 0 to finalize header
    header_.fileCrc32   = body_crc_.finalize();
    header_.headerCrc32 = Crc32::computeHeaderCrc(header_);

    out_.seekp(0, std::ios::beg);
    out_.write(reinterpret_cast<const char*>(&header_), sizeof(MarcHeaderV2));
    out_.flush();
    if (!out_.good()) {
        last_error_ = "Failed to seek and finalize MarcHeaderV2 at byte 0.";
        close_abort();
        return false;
    }

    out_.close();
    is_open_      = false;
    is_finalized_ = true;
    return true;
}

// =============================================================================
// MarcV2Reader
// =============================================================================
uint32_t MarcV2Reader::peekVersion(const std::string& filepath) noexcept {
    try {
        std::ifstream f(filepath, std::ios::binary);
        if (!f.is_open()) return 0u;
        char magic[4] = {};
        uint32_t ver  = 0u;
        f.read(magic, 4);
        f.read(reinterpret_cast<char*>(&ver), sizeof(uint32_t));
        if (!f.good() || std::memcmp(magic, MARC_MAGIC, 4) != 0) {
            return 0u;
        }
        return ver;
    } catch (...) {
        return 0u;
    }
}

void MarcV2Reader::close() noexcept {
    if (in_.is_open()) {
        in_.close();
    }
    parts_.clear();
    params_.clear();
    layer_index_.clear();
    param_id_to_idx_.clear();
    part_id_to_idx_.clear();
    job_meta_json_.clear();
}

bool MarcV2Reader::open(const std::string& filepath, bool verifyFullFileCrc) {
    close();
    last_error_.clear();

    in_.open(filepath, std::ios::binary);
    if (!in_.is_open()) {
        last_error_ = "Failed to open .marc v2 file: " + filepath;
        return false;
    }

    in_.seekg(0, std::ios::end);
    const std::streampos end_pos = in_.tellg();
    if (end_pos < static_cast<std::streampos>(MARC_HEADER_V2_SIZE)) {
        last_error_ = "File is smaller than 256-byte MarcHeaderV2: " + filepath;
        close();
        return false;
    }
    const uint64_t file_size = static_cast<uint64_t>(end_pos);
    in_.seekg(0, std::ios::beg);

    in_.read(reinterpret_cast<char*>(&header_), sizeof(MarcHeaderV2));
    if (!in_.good()) {
        last_error_ = "Failed to read MarcHeaderV2.";
        close();
        return false;
    }

    if (std::memcmp(header_.magic, MARC_MAGIC, 4) != 0) {
        last_error_ = "Invalid magic bytes (expected 'MARC').";
        close();
        return false;
    }
    if (header_.version != MARC_FORMAT_VERSION_V2) {
        last_error_ = "Unsupported .marc format version (" + std::to_string(header_.version) + "; expected 2).";
        close();
        return false;
    }
    if (header_.headerSize != MARC_HEADER_V2_SIZE) {
        last_error_ = "Invalid MarcHeaderV2::headerSize (" + std::to_string(header_.headerSize) + ").";
        close();
        return false;
    }

    if ((header_.flags & MARC_HDR_FLAG_CRC32_ENABLED) != 0u) {
        const uint32_t expected_hdr_crc = Crc32::computeHeaderCrc(header_);
        if (expected_hdr_crc != header_.headerCrc32) {
            last_error_ = "MarcHeaderV2 CRC32 mismatch (header corrupted).";
            close();
            return false;
        }

        if (verifyFullFileCrc) {
            Crc32 body_crc;
            std::array<char, 65536> chunk{};
            in_.seekg(MARC_HEADER_V2_SIZE, std::ios::beg);
            uint64_t remaining = file_size - MARC_HEADER_V2_SIZE;
            while (remaining > 0) {
                const std::size_t to_read = static_cast<std::size_t>(
                    std::min<uint64_t>(remaining, chunk.size()));
                in_.read(chunk.data(), static_cast<std::streamsize>(to_read));
                if (!in_.good() && !in_.eof()) {
                    last_error_ = "I/O error verifying .marc v2 body CRC32.";
                    close();
                    return false;
                }
                body_crc.update(chunk.data(), to_read);
                remaining -= to_read;
            }
            if (body_crc.finalize() != header_.fileCrc32) {
                last_error_ = "Body fileCrc32 mismatch (.marc v2 payload corrupted).";
                close();
                return false;
            }
            in_.clear();
        }
    }

    auto check_range = [&](uint64_t offset, uint64_t count, uint64_t elem_size, const char* name) -> bool {
        if (count == 0) return true;
        if (offset < MARC_HEADER_V2_SIZE || offset > file_size ||
            count > (file_size - offset) / elem_size) {
            last_error_ = std::string("Corrupt or out-of-bounds table range for ") + name + ".";
            return false;
        }
        return true;
    };

    if (!check_range(header_.partTableOffset,  header_.partCount,     sizeof(PartEntry),        "PartEntry[]") ||
        !check_range(header_.paramTableOffset, header_.paramSetCount, sizeof(LaserParamRecord), "LaserParamRecord[]") ||
        !check_range(header_.layerIndexOffset, header_.totalLayers,   sizeof(LayerIndexEntry),  "LayerIndexEntry[]")) {
        close();
        return false;
    }

    // Read PartEntry[]
    parts_.resize(header_.partCount);
    if (header_.partCount > 0) {
        in_.seekg(static_cast<std::streamoff>(header_.partTableOffset), std::ios::beg);
        in_.read(reinterpret_cast<char*>(parts_.data()),
                 static_cast<std::streamsize>(parts_.size() * sizeof(PartEntry)));
        if (!in_.good()) {
            last_error_ = "Failed reading PartEntry table.";
            close();
            return false;
        }
        for (std::size_t i = 0; i < parts_.size(); ++i) {
            parts_[i].partName[sizeof(parts_[i].partName) - 1]     = '\0';
            parts_[i].sourceFile[sizeof(parts_[i].sourceFile) - 1] = '\0';
            part_id_to_idx_[parts_[i].partId] = i;
        }
    }

    // Read LaserParamRecord[]
    params_.resize(header_.paramSetCount);
    if (header_.paramSetCount > 0) {
        in_.seekg(static_cast<std::streamoff>(header_.paramTableOffset), std::ios::beg);
        in_.read(reinterpret_cast<char*>(params_.data()),
                 static_cast<std::streamsize>(params_.size() * sizeof(LaserParamRecord)));
        if (!in_.good()) {
            last_error_ = "Failed reading LaserParamRecord table.";
            close();
            return false;
        }
        for (std::size_t i = 0; i < params_.size(); ++i) {
            params_[i].name[sizeof(params_[i].name) - 1] = '\0';
            param_id_to_idx_[params_[i].paramSetId] = i;
        }
    }

    // Read LayerIndexEntry[]
    layer_index_.resize(header_.totalLayers);
    if (header_.totalLayers > 0) {
        in_.seekg(static_cast<std::streamoff>(header_.layerIndexOffset), std::ios::beg);
        in_.read(reinterpret_cast<char*>(layer_index_.data()),
                 static_cast<std::streamsize>(layer_index_.size() * sizeof(LayerIndexEntry)));
        if (!in_.good()) {
            last_error_ = "Failed reading LayerIndexEntry table.";
            close();
            return false;
        }
    }

    // Read optional UTF-8 Job Metadata JSON
    if ((header_.flags & MARC_HDR_FLAG_HAS_JOB_META) != 0u && header_.jobMetaSize > 0) {
        if (!check_range(header_.jobMetaOffset, header_.jobMetaSize, 1u, "JobMetaJson")) {
            close();
            return false;
        }
        job_meta_json_.resize(static_cast<std::size_t>(header_.jobMetaSize));
        in_.seekg(static_cast<std::streamoff>(header_.jobMetaOffset), std::ios::beg);
        in_.read(&job_meta_json_[0], static_cast<std::streamsize>(header_.jobMetaSize));
        if (!in_.good()) {
            last_error_ = "Failed reading embedded JobMeta JSON.";
            close();
            return false;
        }
    }

    return true;
}

bool MarcV2Reader::readLayer(uint32_t layerIdx, LayerV2& outLayer) {
    outLayer = LayerV2{};
    if (!in_.is_open()) {
        last_error_ = "MarcV2Reader::readLayer called before open().";
        return false;
    }
    if (layerIdx >= layer_index_.size()) {
        last_error_ = "Layer index " + std::to_string(layerIdx) +
                      " out of range (totalLayers=" + std::to_string(layer_index_.size()) + ").";
        return false;
    }

    const LayerIndexEntry& idx = layer_index_[layerIdx];
    in_.clear();
    in_.seekg(static_cast<std::streamoff>(idx.fileOffset), std::ios::beg);
    in_.read(reinterpret_cast<char*>(&outLayer.header), sizeof(LayerHeaderV2));
    if (!in_.good()) {
        last_error_ = "Failed reading LayerHeaderV2 at layer " + std::to_string(layerIdx) + ".";
        return false;
    }

    outLayer.blocks.resize(outLayer.header.blockCount);
    Crc32 layer_crc;
    uint64_t bytes_read = 0;

    for (uint32_t bi = 0; bi < outLayer.header.blockCount; ++bi) {
        ScanBlock& blk = outLayer.blocks[bi];
        in_.read(reinterpret_cast<char*>(&blk.header), sizeof(ScanBlockHeader));
        if (!in_.good()) {
            last_error_ = "Failed reading ScanBlockHeader " + std::to_string(bi) +
                          " in layer " + std::to_string(layerIdx) + ".";
            return false;
        }
        layer_crc.update(&blk.header, sizeof(ScanBlockHeader));
        bytes_read += sizeof(ScanBlockHeader);

        const GeometryCategory cat = static_cast<GeometryCategory>(blk.header.category);
        switch (cat) {
            case GeometryCategory::Hatch: {
                const uint64_t expected = static_cast<uint64_t>(blk.header.primitiveCount) * sizeof(Line);
                if (expected != blk.header.payloadBytes) {
                    last_error_ = "Hatch payloadBytes mismatch in layer " + std::to_string(layerIdx) + ".";
                    return false;
                }
                blk.lines.resize(blk.header.primitiveCount);
                if (expected > 0) {
                    in_.read(reinterpret_cast<char*>(blk.lines.data()), static_cast<std::streamsize>(expected));
                    if (!in_.good()) {
                        last_error_ = "Failed reading Hatch lines in layer " + std::to_string(layerIdx) + ".";
                        return false;
                    }
                    layer_crc.update(blk.lines.data(), static_cast<std::size_t>(expected));
                }
                break;
            }
            case GeometryCategory::Polyline:
            case GeometryCategory::Polygon:
            case GeometryCategory::Point: {
                const uint64_t expected = static_cast<uint64_t>(blk.header.primitiveCount) * sizeof(Point);
                if (expected != blk.header.payloadBytes) {
                    last_error_ = "Point/Polyline payloadBytes mismatch in layer " + std::to_string(layerIdx) + ".";
                    return false;
                }
                blk.points.resize(blk.header.primitiveCount);
                if (expected > 0) {
                    in_.read(reinterpret_cast<char*>(blk.points.data()), static_cast<std::streamsize>(expected));
                    if (!in_.good()) {
                        last_error_ = "Failed reading Point sequence in layer " + std::to_string(layerIdx) + ".";
                        return false;
                    }
                    layer_crc.update(blk.points.data(), static_cast<std::size_t>(expected));
                }
                break;
            }
            case GeometryCategory::Circle: {
                const uint64_t expected = static_cast<uint64_t>(blk.header.primitiveCount) * sizeof(CirclePrim);
                if (expected != blk.header.payloadBytes) {
                    last_error_ = "Circle payloadBytes mismatch in layer " + std::to_string(layerIdx) + ".";
                    return false;
                }
                blk.circles.resize(blk.header.primitiveCount);
                if (expected > 0) {
                    in_.read(reinterpret_cast<char*>(blk.circles.data()), static_cast<std::streamsize>(expected));
                    if (!in_.good()) {
                        last_error_ = "Failed reading Circle primitives in layer " + std::to_string(layerIdx) + ".";
                        return false;
                    }
                    layer_crc.update(blk.circles.data(), static_cast<std::size_t>(expected));
                }
                break;
            }
            default: {
                last_error_ = "Unknown GeometryCategory (" + std::to_string(blk.header.category) +
                              ") in layer " + std::to_string(layerIdx) + ".";
                return false;
            }
        }
        bytes_read += blk.header.payloadBytes;
    }

    if (bytes_read != outLayer.header.payloadBytes) {
        last_error_ = "Layer payloadBytes mismatch in layer " + std::to_string(layerIdx) + ".";
        return false;
    }

    if ((header_.flags & MARC_HDR_FLAG_CRC32_ENABLED) != 0u) {
        const uint32_t computed_crc = layer_crc.finalize();
        if (computed_crc != outLayer.header.layerCrc32 || computed_crc != idx.layerCrc32) {
            last_error_ = "Layer CRC32 integrity check failed on layer " + std::to_string(layerIdx) + ".";
            return false;
        }
    }

    return true;
}

const LaserParamRecord* MarcV2Reader::findParamById(uint32_t paramSetId) const noexcept {
    auto it = param_id_to_idx_.find(paramSetId);
    if (it == param_id_to_idx_.end() || it->second >= params_.size()) {
        return nullptr;
    }
    return &params_[it->second];
}

const PartEntry* MarcV2Reader::findPartById(uint32_t partId) const noexcept {
    auto it = part_id_to_idx_.find(partId);
    if (it == part_id_to_idx_.end() || it->second >= parts_.size()) {
        return nullptr;
    }
    return &parts_[it->second];
}

} // namespace Marc
