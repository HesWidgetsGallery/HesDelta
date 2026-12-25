#include "Internal/Compression/ZstdPlugin.h"

#if HES_DELTA_HAS_ZSTD

#include <zstd.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <vector>

namespace Hes::Delta::Internal
{
namespace
{

constexpr std::size_t kZstdIoChunkBytes = 64u * 1024u;

struct ZstdDecSession
{
    const hpatch_TStreamInput* codeStream{nullptr};
    hpatch_StreamPos_t         codePos{0};
    hpatch_StreamPos_t         codeEnd{0};
    ZSTD_DStream*              dstream{nullptr};
    std::vector<unsigned char> inBuf;
    std::vector<unsigned char> outBuf;
    ZSTD_inBuffer              zIn{nullptr, 0, 0};
    std::size_t                outReadPos{0};
    std::size_t                outAvail{0};
};

hpatch_BOOL zstdIsCanOpen(const char* compressType)
{
    return (compressType != nullptr && std::strcmp(compressType, "zstd") == 0) ? hpatch_TRUE : hpatch_FALSE;
}

hpatch_decompressHandle zstdOpen(
    hpatch_TDecompress* decompressPlugin,
    hpatch_StreamPos_t /*dataSize*/,
    const hpatch_TStreamInput* codeStream,
    hpatch_StreamPos_t code_begin,
    hpatch_StreamPos_t code_end)
{
    try
    {
        auto* sess = new ZstdDecSession();
        sess->dstream = ZSTD_createDStream();
        if (sess->dstream == nullptr)
        {
            delete sess;
            if (decompressPlugin != nullptr) _hpatch_update_decError(decompressPlugin, hpatch_dec_mem_error);
            return nullptr;
        }
        const std::size_t initRes = ZSTD_initDStream(sess->dstream);
        if (ZSTD_isError(initRes))
        {
            ZSTD_freeDStream(sess->dstream);
            delete sess;
            if (decompressPlugin != nullptr) _hpatch_update_decError(decompressPlugin, hpatch_dec_open_error);
            return nullptr;
        }

        sess->codeStream = codeStream;
        sess->codePos    = code_begin;
        sess->codeEnd    = code_end;
        sess->inBuf.resize(std::max<std::size_t>(ZSTD_DStreamInSize(), kZstdIoChunkBytes));
        sess->outBuf.resize(std::max<std::size_t>(ZSTD_DStreamOutSize(), kZstdIoChunkBytes));
        sess->zIn        = ZSTD_inBuffer{sess->inBuf.data(), 0, 0};
        sess->outReadPos = 0;
        sess->outAvail   = 0;
        return sess;
    }
    catch (...)
    {
        if (decompressPlugin != nullptr) _hpatch_update_decError(decompressPlugin, hpatch_dec_mem_error);
        return nullptr;
    }
}

hpatch_BOOL zstdClose(hpatch_TDecompress* /*decompressPlugin*/, hpatch_decompressHandle handle)
{
    auto* sess = static_cast<ZstdDecSession*>(handle);
    if (sess != nullptr)
    {
        if (sess->dstream != nullptr)
        {
            ZSTD_freeDStream(sess->dstream);
        }
        delete sess;
    }
    return hpatch_TRUE;
}

hpatch_BOOL zstdDecompressPart(
    hpatch_decompressHandle handle,
    unsigned char* out_part_data,
    unsigned char* out_part_data_end)
{
    auto* sess = static_cast<ZstdDecSession*>(handle);
    if (sess == nullptr || sess->dstream == nullptr) return hpatch_FALSE;

    while (out_part_data < out_part_data_end)
    {
        if (sess->outReadPos < sess->outAvail)
        {
            const std::size_t want = static_cast<std::size_t>(out_part_data_end - out_part_data);
            const std::size_t take = std::min(want, sess->outAvail - sess->outReadPos);
            std::memcpy(out_part_data, sess->outBuf.data() + sess->outReadPos, take);
            out_part_data    += take;
            sess->outReadPos += take;
            continue;
        }

        if (sess->zIn.pos >= sess->zIn.size)
        {
            if (sess->codePos < sess->codeEnd)
            {
                const hpatch_StreamPos_t rem = sess->codeEnd - sess->codePos;
                const std::size_t toRead = static_cast<std::size_t>(
                    std::min<hpatch_StreamPos_t>(rem, sess->inBuf.size()));
                if (!sess->codeStream->read(
                        sess->codeStream,
                        sess->codePos,
                        sess->inBuf.data(),
                        sess->inBuf.data() + toRead))
                {
                    return hpatch_FALSE;
                }
                sess->codePos += toRead;
                sess->zIn.src  = sess->inBuf.data();
                sess->zIn.size = toRead;
                sess->zIn.pos  = 0;
            }
        }

        ZSTD_outBuffer zOut{sess->outBuf.data(), sess->outBuf.size(), 0};
        const std::size_t ret = ZSTD_decompressStream(sess->dstream, &zOut, &sess->zIn);
        if (ZSTD_isError(ret))
        {
            return hpatch_FALSE;
        }
        sess->outReadPos = 0;
        sess->outAvail   = zOut.pos;

        if (sess->outAvail == 0 && sess->zIn.pos >= sess->zIn.size && sess->codePos >= sess->codeEnd)
        {
            // Stream ended before producing requested uncompressed bytes -> truncated/corrupt
            return hpatch_FALSE;
        }
    }
    return hpatch_TRUE;
}

#if HES_DELTA_HAS_DIFF
const char* zstdCompressType()
{
    return "zstd";
}

hpatch_StreamPos_t zstdMaxCompressedSize(hpatch_StreamPos_t dataSize)
{
    return dataSize + (dataSize >> 7u) + 1024u;
}

int zstdSetParallelThreads(hdiff_TCompress* compressPlugin, int threadNum)
{
    auto* self = reinterpret_cast<ZstdCompressPlugin*>(compressPlugin);
    if (self != nullptr)
    {
        self->threadCount = std::clamp(threadNum, 1, 8);
        return self->threadCount;
    }
    return 1;
}

hpatch_StreamPos_t zstdCompress(
    const hdiff_TCompress* compressPlugin,
    const hpatch_TStreamOutput* out_code,
    const hpatch_TStreamInput* in_data)
{
    const auto* self = reinterpret_cast<const ZstdCompressPlugin*>(compressPlugin);
    if (self == nullptr || out_code == nullptr || in_data == nullptr)
    {
        return 0;
    }

    ZSTD_CCtx* cctx = ZSTD_createCCtx();
    if (cctx == nullptr) return 0;

    struct CtxGuard
    {
        ZSTD_CCtx* p;
        ~CtxGuard() { ZSTD_freeCCtx(p); }
    } guard{cctx};

    const int level = std::clamp(self->compressionLevel, 1, 19);
    if (ZSTD_isError(ZSTD_CCtx_setParameter(cctx, ZSTD_c_compressionLevel, level)))
    {
        return 0;
    }
    if (in_data->streamSize > 0)
    {
        (void)ZSTD_CCtx_setPledgedSrcSize(cctx, in_data->streamSize);
    }

    std::vector<unsigned char> inBuf(std::max<std::size_t>(ZSTD_CStreamInSize(), kZstdIoChunkBytes));
    std::vector<unsigned char> outBuf(std::max<std::size_t>(ZSTD_CStreamOutSize(), kZstdIoChunkBytes));

    hpatch_StreamPos_t inPos  = 0;
    hpatch_StreamPos_t outPos = 0;

    while (true)
    {
        const hpatch_StreamPos_t rem = in_data->streamSize - inPos;
        const std::size_t toRead = static_cast<std::size_t>(
            std::min<hpatch_StreamPos_t>(rem, inBuf.size()));
        if (toRead > 0)
        {
            if (!in_data->read(in_data, inPos, inBuf.data(), inBuf.data() + toRead))
            {
                return 0;
            }
            inPos += toRead;
        }
        const bool lastChunk = (inPos >= in_data->streamSize);
        const ZSTD_EndDirective mode = lastChunk ? ZSTD_e_end : ZSTD_e_continue;

        ZSTD_inBuffer zIn{inBuf.data(), toRead, 0};
        bool finished = false;
        while (!finished)
        {
            ZSTD_outBuffer zOut{outBuf.data(), outBuf.size(), 0};
            const std::size_t remaining = ZSTD_compressStream2(cctx, &zOut, &zIn, mode);
            if (ZSTD_isError(remaining))
            {
                return 0;
            }
            if (zOut.pos > 0)
            {
                if (!out_code->write(out_code, outPos, outBuf.data(), outBuf.data() + zOut.pos))
                {
                    return 0;
                }
                outPos += zOut.pos;
            }
            finished = lastChunk ? (remaining == 0) : (zIn.pos == zIn.size);
        }
        if (lastChunk) break;
    }

    return outPos;
}
#endif

} // namespace

ZstdDecompressPlugin::ZstdDecompressPlugin() noexcept
{
    plugin.is_can_open     = zstdIsCanOpen;
    plugin.open            = zstdOpen;
    plugin.close           = zstdClose;
    plugin.decompress_part = zstdDecompressPart;
    plugin.reset_code      = nullptr;
    plugin.decError        = hpatch_dec_ok;
    plugin.dec_threadNum   = 1;
}

#if HES_DELTA_HAS_DIFF
ZstdCompressPlugin::ZstdCompressPlugin(int level, std::size_t threads) noexcept
    : compressionLevel(std::clamp(level, 1, 19))
    , threadCount(static_cast<int>(std::clamp<std::size_t>(threads == 0 ? 1 : threads, 1u, 8u)))
{
    plugin.compressType            = zstdCompressType;
    plugin.maxCompressedSize       = zstdMaxCompressedSize;
    plugin.setParallelThreadNumber = zstdSetParallelThreads;
    plugin.compress                = zstdCompress;
    plugin.compressTypeForDisplay  = zstdCompressType;
}
#endif

} // namespace Hes::Delta::Internal

#endif // HES_DELTA_HAS_ZSTD
