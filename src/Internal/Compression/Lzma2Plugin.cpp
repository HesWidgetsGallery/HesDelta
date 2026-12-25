#include "Internal/Compression/Lzma2Plugin.h"

#if HES_DELTA_HAS_LZMA2

#ifdef _MSC_VER
    #pragma warning(push)
    #pragma warning(disable: 4100 4244 4267)
#endif
extern "C"
{
#include <Lzma2Dec.h>
#if HES_DELTA_HAS_DIFF
    #include <Lzma2Enc.h>
    #include <MtCoder.h>
#endif
}
#ifdef _MSC_VER
    #pragma warning(pop)
#endif

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

namespace Hes::Delta::Internal
{
namespace
{

constexpr std::size_t kLzma2IoChunkBytes = 64u * 1024u;

void* lzmaAlloc(ISzAllocPtr /*p*/, std::size_t size)
{
    return (size == 0) ? nullptr : std::malloc(size);
}

void lzmaFree(ISzAllocPtr /*p*/, void* address)
{
    std::free(address);
}

const ISzAlloc kLzmaAllocator = {&lzmaAlloc, &lzmaFree};

struct Lzma2DecSession
{
    const hpatch_TStreamInput* codeStream{nullptr};
    hpatch_StreamPos_t         codePos{0};
    hpatch_StreamPos_t         codeEnd{0};
    CLzma2Dec                  dec{};
    bool                       allocated{false};
    std::size_t                dicCopyPos{0};
    std::vector<unsigned char> inBuf;
    std::size_t                inPos{0};
    std::size_t                inAvail{0};
};

hpatch_BOOL lzma2IsCanOpen(const char* compressType)
{
    return (compressType != nullptr && std::strcmp(compressType, "lzma2") == 0) ? hpatch_TRUE : hpatch_FALSE;
}

hpatch_decompressHandle lzma2Open(
    hpatch_TDecompress* decompressPlugin,
    hpatch_StreamPos_t /*dataSize*/,
    const hpatch_TStreamInput* codeStream,
    hpatch_StreamPos_t code_begin,
    hpatch_StreamPos_t code_end)
{
    try
    {
        if (decompressPlugin == nullptr || codeStream == nullptr || code_end <= code_begin)
        {
            if (decompressPlugin != nullptr) _hpatch_update_decError(decompressPlugin, hpatch_dec_open_error);
            return nullptr;
        }

        unsigned char propByte = 0;
        if (!codeStream->read(codeStream, code_begin, &propByte, &propByte + 1))
        {
            _hpatch_update_decError(decompressPlugin, hpatch_dec_open_error);
            return nullptr;
        }
        ++code_begin;

        // Strict dictionary-size bomb check BEFORE allocating LZMA2 dictionary!
        if (propByte > 40u)
        {
            _hpatch_update_decError(decompressPlugin, hpatch_dec_open_error);
            return nullptr;
        }
        const std::uint64_t dictSize =
            (propByte == 40u)
                ? 0xFFFFFFFFull
                : ((2ull | (static_cast<std::uint64_t>(propByte) & 1ull))
                   << (static_cast<std::uint64_t>(propByte) / 2ull + 11ull));

        const auto* wrapper = reinterpret_cast<const Lzma2DecompressPlugin*>(decompressPlugin);
        const std::uint64_t maxDict = std::max<std::uint64_t>(wrapper->maxDictionaryBytes, 4ull * 1024ull * 1024ull);
        if (dictSize > maxDict)
        {
            _hpatch_update_decError(decompressPlugin, hpatch_dec_mem_error);
            return nullptr;
        }

        auto* sess = new Lzma2DecSession();
        sess->codeStream = codeStream;
        sess->codePos    = code_begin;
        sess->codeEnd    = code_end;
        sess->inBuf.resize(kLzma2IoChunkBytes);
        sess->inPos      = 0;
        sess->inAvail    = 0;
        sess->dicCopyPos = 0;

        Lzma2Dec_Construct(&sess->dec);
        const SRes allocRes = Lzma2Dec_Allocate(&sess->dec, propByte, &kLzmaAllocator);
        if (allocRes != SZ_OK)
        {
            delete sess;
            _hpatch_update_decError(decompressPlugin, hpatch_dec_mem_error);
            return nullptr;
        }
        sess->allocated = true;
        Lzma2Dec_Init(&sess->dec);
        return sess;
    }
    catch (...)
    {
        if (decompressPlugin != nullptr) _hpatch_update_decError(decompressPlugin, hpatch_dec_mem_error);
        return nullptr;
    }
}

hpatch_BOOL lzma2Close(hpatch_TDecompress* /*decompressPlugin*/, hpatch_decompressHandle handle)
{
    auto* sess = static_cast<Lzma2DecSession*>(handle);
    if (sess != nullptr)
    {
        if (sess->allocated)
        {
            Lzma2Dec_Free(&sess->dec, &kLzmaAllocator);
            sess->allocated = false;
        }
        delete sess;
    }
    return hpatch_TRUE;
}

hpatch_BOOL lzma2DecompressPart(
    hpatch_decompressHandle handle,
    unsigned char* out_part_data,
    unsigned char* out_part_data_end)
{
    auto* sess = static_cast<Lzma2DecSession*>(handle);
    if (sess == nullptr || !sess->allocated) return hpatch_FALSE;

    unsigned char* outCur = out_part_data;
    while (outCur < out_part_data_end)
    {
        const std::size_t availDic = sess->dec.decoder.dicPos - sess->dicCopyPos;
        if (availDic > 0)
        {
            const std::size_t want = static_cast<std::size_t>(out_part_data_end - outCur);
            const std::size_t take = std::min(want, availDic);
            std::memcpy(outCur, sess->dec.decoder.dic + sess->dicCopyPos, take);
            outCur += take;
            sess->dicCopyPos += take;
            if (sess->dec.decoder.dicPos == sess->dec.decoder.dicBufSize &&
                sess->dec.decoder.dicPos == sess->dicCopyPos)
            {
                sess->dec.decoder.dicPos = 0;
                sess->dicCopyPos         = 0;
            }
            continue;
        }

        if (sess->inPos >= sess->inAvail && sess->codePos < sess->codeEnd)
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
            sess->inPos    = 0;
            sess->inAvail  = toRead;
        }

        SizeT inSize = sess->inAvail - sess->inPos;
        const std::size_t prevDicPos = sess->dec.decoder.dicPos;
        ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
        const SRes res = Lzma2Dec_DecodeToDic(
            &sess->dec,
            sess->dec.decoder.dicBufSize,
            sess->inBuf.data() + sess->inPos,
            &inSize,
            LZMA_FINISH_ANY,
            &status);
        if (res != SZ_OK)
        {
            return hpatch_FALSE;
        }
        sess->inPos += inSize;
        if (inSize == 0 && sess->dec.decoder.dicPos == prevDicPos)
        {
            // No forward progress -> truncated/corrupt LZMA2 stream
            return hpatch_FALSE;
        }
    }
    return hpatch_TRUE;
}

#if HES_DELTA_HAS_DIFF
struct Lzma2SeqInStream
{
    ISeqInStream               base{};
    const hpatch_TStreamInput* inStream{nullptr};
    hpatch_StreamPos_t         pos{0};
};

struct Lzma2SeqOutStream
{
    ISeqOutStream               base{};
    const hpatch_TStreamOutput* outStream{nullptr};
    hpatch_StreamPos_t          pos{0};
    bool                        failed{false};
};

SRes lzma2SeqRead(ISeqInStreamPtr p, void* buf, std::size_t* size)
{
    auto* self = reinterpret_cast<Lzma2SeqInStream*>(const_cast<ISeqInStream*>(p));
    if (self == nullptr || self->inStream == nullptr || size == nullptr)
    {
        return SZ_ERROR_PARAM;
    }
    if (self->pos >= self->inStream->streamSize)
    {
        *size = 0;
        return SZ_OK;
    }
    const hpatch_StreamPos_t rem = self->inStream->streamSize - self->pos;
    const std::size_t toRead = static_cast<std::size_t>(std::min<hpatch_StreamPos_t>(rem, *size));
    if (toRead > 0)
    {
        auto* dst = static_cast<unsigned char*>(buf);
        if (!self->inStream->read(self->inStream, self->pos, dst, dst + toRead))
        {
            *size = 0;
            return SZ_ERROR_READ;
        }
        self->pos += toRead;
    }
    *size = toRead;
    return SZ_OK;
}

std::size_t lzma2SeqWrite(ISeqOutStreamPtr p, const void* buf, std::size_t size)
{
    auto* self = reinterpret_cast<Lzma2SeqOutStream*>(const_cast<ISeqOutStream*>(p));
    if (self == nullptr || self->outStream == nullptr)
    {
        return 0;
    }
    if (size == 0) return 0;
    const auto* src = static_cast<const unsigned char*>(buf);
    if (!self->outStream->write(self->outStream, self->pos, src, src + size))
    {
        self->failed = true;
        return 0;
    }
    self->pos += size;
    return size;
}

const char* lzma2CompressType()
{
    return "lzma2";
}

hpatch_StreamPos_t lzma2MaxCompressedSize(hpatch_StreamPos_t dataSize)
{
    return dataSize + (dataSize >> 6u) + 4096u;
}

int lzma2SetParallelThreads(hdiff_TCompress* compressPlugin, int threadNum)
{
    auto* self = reinterpret_cast<Lzma2CompressPlugin*>(compressPlugin);
    if (self != nullptr)
    {
        self->threadCount = std::clamp(threadNum, 1, 8);
        return self->threadCount;
    }
    return 1;
}

hpatch_StreamPos_t lzma2Compress(
    const hdiff_TCompress* compressPlugin,
    const hpatch_TStreamOutput* out_code,
    const hpatch_TStreamInput* in_data)
{
    const auto* self = reinterpret_cast<const Lzma2CompressPlugin*>(compressPlugin);
    if (self == nullptr || out_code == nullptr || in_data == nullptr)
    {
        return 0;
    }

    CLzma2EncHandle enc = Lzma2Enc_Create(&kLzmaAllocator, &kLzmaAllocator);
    if (enc == nullptr) return 0;

    struct EncGuard
    {
        CLzma2EncHandle h;
        ~EncGuard() { Lzma2Enc_Destroy(h); }
    } guard{enc};

    CLzma2EncProps props{};
    Lzma2EncProps_Init(&props);
    props.lzmaProps.level      = std::clamp(self->compressionLevel, 0, 9);
    props.lzmaProps.dictSize   = static_cast<UInt32>(std::clamp<std::size_t>(self->dictSizeBytes, 64u * 1024u, 32u * 1024u * 1024u));
    props.lzmaProps.reduceSize = in_data->streamSize;
    props.blockSize            = LZMA2_ENC_PROPS_BLOCK_SIZE_AUTO;
    props.numTotalThreads      = std::clamp(self->threadCount, 1, 8);
    Lzma2EncProps_Normalize(&props);

    if (Lzma2Enc_SetProps(enc, &props) != SZ_OK)
    {
        return 0;
    }

    Lzma2SeqOutStream outSeq{};
    outSeq.base.Write = &lzma2SeqWrite;
    outSeq.outStream  = out_code;

    Lzma2SeqInStream inSeq{};
    inSeq.base.Read = &lzma2SeqRead;
    inSeq.inStream  = in_data;

    const Byte propByte = Lzma2Enc_WriteProperties(enc);
    if (lzma2SeqWrite(&outSeq.base, &propByte, 1) != 1)
    {
        return 0;
    }

    const SRes ret = Lzma2Enc_Encode2(
        enc,
        &outSeq.base,
        nullptr,
        nullptr,
        &inSeq.base,
        nullptr,
        0u,
        nullptr);
    if (ret != SZ_OK || outSeq.failed)
    {
        return 0;
    }
    return outSeq.pos;
}
#endif // HES_DELTA_HAS_DIFF

} // namespace

Lzma2DecompressPlugin::Lzma2DecompressPlugin(std::size_t maxDictBytes) noexcept
    : maxDictionaryBytes(maxDictBytes)
{
    plugin.is_can_open     = lzma2IsCanOpen;
    plugin.open            = lzma2Open;
    plugin.close           = lzma2Close;
    plugin.decompress_part = lzma2DecompressPart;
    plugin.reset_code      = nullptr;
    plugin.decError        = hpatch_dec_ok;
    plugin.dec_threadNum   = 1;
}

#if HES_DELTA_HAS_DIFF
Lzma2CompressPlugin::Lzma2CompressPlugin(int level, std::size_t threads) noexcept
    : compressionLevel(std::clamp(level, 0, 9))
    , dictSizeBytes(8u * 1024u * 1024u)
    , threadCount(static_cast<int>(std::clamp<std::size_t>(threads == 0 ? 1 : threads, 1u, 8u)))
{
    plugin.compressType            = lzma2CompressType;
    plugin.maxCompressedSize       = lzma2MaxCompressedSize;
    plugin.setParallelThreadNumber = lzma2SetParallelThreads;
    plugin.compress                = lzma2Compress;
    plugin.compressTypeForDisplay  = lzma2CompressType;
}
#endif

} // namespace Hes::Delta::Internal

#endif // HES_DELTA_HAS_LZMA2
