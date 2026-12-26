#include "marcformatdispatch.h"

#include <filesystem>
#include <fstream>

namespace marc {

namespace {

bool openIfstream(std::ifstream& is, const std::filesystem::path& p) {
#if defined(_WIN32)
    is.open(p.wstring(), std::ios::binary);
#else
    is.open(p.string(), std::ios::binary);
#endif
    return static_cast<bool>(is);
}

} // namespace

MarcFormatDetection detectMarcFormat(const std::wstring& path) {
    MarcFormatDetection d;
    std::ifstream is;
    if (!openIfstream(is, std::filesystem::path(path))) {
        d.error = "Cannot open MARC file";
        return d;
    }

    char magic[4] = {0, 0, 0, 0};
    uint32_t version = 0;
    uint32_t headerSize = 0;

    is.read(magic, 4);
    is.read(reinterpret_cast<char*>(&version), sizeof(version));
    is.read(reinterpret_cast<char*>(&headerSize), sizeof(headerSize));

    if (!is) {
        d.error = "MARC file too small to read header (magic + version + headerSize)";
        return d;
    }

    const bool magicOk = (magic[0] == 'M' && magic[1] == 'A' &&
                          magic[2] == 'R' && magic[3] == 'C');
    if (!magicOk) {
        d.error = "Invalid MARC magic header";
        return d;
    }

    d.version = version;

    // MarcHeaderV2::headerSize (u32 @ byte offset 8) is the fixed 256 sentinel.
    // The legacy MarcHeader stores totalLayers at byte offset 8, so a legacy file
    // is only ever misclassified if it has version==2 AND totalLayers==256
    // (a build with exactly 256 layers), in which case MarcV2Reader::open() will
    // reject it cleanly via its own headerSize/CRC checks.
    if (version == 2u && headerSize == 256u) {
        d.kind = MarcFormatKind::V2;
        return d;
    }

    d.kind = MarcFormatKind::LegacyV1;
    return d;
}

MarcFormatDetection detectMarcFormat(const std::string& path) {
    return detectMarcFormat(std::filesystem::path(path).wstring());
}

} // namespace marc
