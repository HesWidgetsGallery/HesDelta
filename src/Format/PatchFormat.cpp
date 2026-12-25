#include <Hes/Delta/Format/PatchFormat.h>

namespace Hes::Delta::Format
{

std::string_view toString(PatchFormat format) noexcept
{
    switch (format)
    {
    case PatchFormat::HDiffDirZstd:   return "hdiff-dir-zstd";
    case PatchFormat::HDiffDirRaw:    return "hdiff-dir-raw";
    case PatchFormat::HDiffFileZstd:  return "hdiff-file-zstd";
    case PatchFormat::HDiffFileRaw:   return "hdiff-file-raw";
    case PatchFormat::HDiffDirLzma2:  return "hdiff-dir-lzma2";
    case PatchFormat::HDiffFileLzma2: return "hdiff-file-lzma2";
    }
    return "unknown";
}

Result<PatchFormat> parsePatchFormat(std::string_view text) noexcept
{
    if (text == "hdiff-dir-zstd")   return PatchFormat::HDiffDirZstd;
    if (text == "hdiff-dir-raw")    return PatchFormat::HDiffDirRaw;
    if (text == "hdiff-file-zstd")  return PatchFormat::HDiffFileZstd;
    if (text == "hdiff-file-raw")   return PatchFormat::HDiffFileRaw;
    if (text == "hdiff-dir-lzma2")  return PatchFormat::HDiffDirLzma2;
    if (text == "hdiff-file-lzma2") return PatchFormat::HDiffFileLzma2;

    try
    {
        return std::unexpected(makeError(
            ErrorCode::UnsupportedFormat,
            "Unsupported patch format: '" + std::string(text) + "'"));
    }
    catch (...)
    {
        return std::unexpected(makeError(ErrorCode::UnsupportedFormat));
    }
}

bool isDirectoryFormat(PatchFormat format) noexcept
{
    return format == PatchFormat::HDiffDirZstd ||
           format == PatchFormat::HDiffDirRaw ||
           format == PatchFormat::HDiffDirLzma2;
}

bool usesZstd(PatchFormat format) noexcept
{
    return format == PatchFormat::HDiffDirZstd ||
           format == PatchFormat::HDiffFileZstd;
}

bool usesLzma2(PatchFormat format) noexcept
{
    return format == PatchFormat::HDiffDirLzma2 ||
           format == PatchFormat::HDiffFileLzma2;
}

} // namespace Hes::Delta::Format
