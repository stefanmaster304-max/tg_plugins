// hs_decode.h — decodificadores de áudio da HS Sound (substitui o FMOD na
// decodificação; Steam Audio continua cuidando da espacialização).
//
// Header-only C++17. Inclua em UMA unidade de tradução (a implementação dos
// vendors vai junto). Para incluir as declarações em outras TUs sem duplicar
// símbolos, defina HSDEC_NO_IMPLEMENTATION nelas e inclua sem a macro em
// exatamente uma TU.
//
// Vendors (domínio público / MIT-0), caminho padrão relativo a este header:
//   ../vendor/stb_vorbis.c   (Ogg Vorbis, pushdata)
//   ../vendor/dr_mp3.h       (MP3)
//   ../vendor/dr_wav.h       (WAV/AIFF: PCM 8/16/24/32, float, ADPCM MS/IMA,
//                             A-law/mu-law — o que o dr_wav decodificar)
// Para outro layout, defina antes do include, ex.:
//   #define HSDEC_STB_VORBIS_INCLUDE "vendor/stb_vorbis.c"
//   #define HSDEC_DR_MP3_INCLUDE     "vendor/dr_mp3.h"
//   #define HSDEC_DR_WAV_INCLUDE     "vendor/dr_wav.h"
//
// Formatos suportados (detecção por magic bytes, nunca por extensão):
//   - Ogg Vorbis  (stb_vorbis em pushdata: funciona em stream sem seek)
//   - MP3         (dr_mp3 via callbacks; stream sem seek/tamanho funciona)
//   - WAV / AIFF  (dr_wav via callbacks)
// Ogg Opus NÃO é suportado: não há decoder Opus pequeno em domínio público
// para embutir (libopus é uma lib externa grande). Arquivo .opus retorna
// erro claro em Decoder::open. O voice chat usa PCM push, não arquivo Opus,
// então isso não bloqueia o chat de voz. FLAC e outros também retornam
// erro claro de formato não suportado.
//
// Contrato da Source:
//   - Decoder::open espera a fonte posicionada no INÍCIO do fluxo.
//   - read() pode devolver menos bytes que o pedido (leitura curta), mas
//     devolver 0 significa EOF ou erro definitivo — nunca "tentaria de novo".
//     Numa fonte de rede, read() deve bloquear até ter algum dado ou EOF.
//   - seek(pos) é absoluto, em bytes; se falhar, NÃO pode mover a posição.
//   - tell() devolve a posição absoluta ou -1 se desconhecida.
//   - size() devolve o tamanho total ou -1 se desconhecido/stream.
//   - Fonte sem seek (seek() sempre false) e/ou sem size: MP3 e Vorbis
//     decodificam incrementalmente; length_frames() == -1 (exceção: MP3
//     com header Xing/Info traz a contagem exata mesmo em stream — length
//     conhecido NÃO significa seekável); seek_frame só anda para frente
//     (decodificando e descartando), para trás falha.
//
// Decoder:
//   - Saída: float interleaved, canais/rate nativos do arquivo (sem
//     resample nem downmix — isso é do mixer).
//   - read_frames devolve frames exatos; no EOF parcial devolve o que
//     resta e a chamada seguinte devolve 0. Loop sem clique é do mixer.
//   - seek_frame é sample-accurate nos formatos seekáveis (WAV exato;
//     Vorbis por resync de página + descarte exato; MP3 via dr_mp3 com
//     descarte dos frames líderes). Seek além do fim (length conhecido)
//     falha sem mover; seek para exatamente length_frames() posiciona no EOF.
//   - tell_frame() conta frames desde a abertura (0 = primeiro frame).
//   - Sem alocação por read_frames no caminho quente: buffers internos são
//     reutilizados (só crescem se um frame do codec for maior que a
//     capacidade já alocada, o que estabiliza após os primeiros frames).
//   - Um Decoder = uma thread por vez. Decoders distintos são independentes.
#pragma once
#ifndef HS_DECODE_H
#define HS_DECODE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace hsdec {

struct Source {
    virtual ~Source();
    virtual size_t read(void* dst, size_t bytes) = 0;
    virtual bool seek(int64_t pos) = 0;
    virtual int64_t tell() = 0;
    virtual int64_t size() = 0; // -1 = desconhecido/stream
};

class FileSource : public Source {
public:
    explicit FileSource(const std::string& path);
    ~FileSource() override;
    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;
    bool ok() const { return file_ != nullptr; }
    size_t read(void* dst, size_t bytes) override;
    bool seek(int64_t pos) override;
    int64_t tell() override;
    int64_t size() override;
private:
    void* file_ = nullptr; // FILE*
    int64_t size_ = -1;
};

class MemorySource : public Source {
public:
    // copy=false: o buffer precisa viver enquanto a fonte viver.
    // copy=true: copia os bytes e o original pode morrer.
    MemorySource(const void* data, size_t bytes, bool copy = false);
    size_t read(void* dst, size_t bytes) override;
    bool seek(int64_t pos) override;
    int64_t tell() override;
    int64_t size() override;
private:
    const uint8_t* data_ = nullptr;
    size_t bytes_ = 0;
    size_t pos_ = 0;
    std::vector<uint8_t> owned_;
};

class CallbackSource : public Source {
public:
    using ReadFn = std::function<size_t(void* dst, size_t bytes)>;
    using SeekFn = std::function<bool(int64_t pos)>;
    using TellFn = std::function<int64_t()>;
    using SizeFn = std::function<int64_t()>;
    // read é obrigatório. Sem seek: fonte sequencial (stream). Sem tell:
    // a posição é rastreada internamente. Sem size: -1.
    explicit CallbackSource(ReadFn read, SeekFn seek = nullptr,
                            TellFn tell = nullptr, SizeFn size = nullptr);
    size_t read(void* dst, size_t bytes) override;
    bool seek(int64_t pos) override;
    int64_t tell() override;
    int64_t size() override;
private:
    ReadFn read_;
    SeekFn seek_;
    TellFn tell_;
    SizeFn size_;
    int64_t pos_ = 0;
};

namespace detail { struct Impl; }

class Decoder {
public:
    // Detecta o formato pelos magic bytes e abre. Em falha devolve nullptr
    // e, se err != nullptr, uma mensagem legível em *err.
    static std::unique_ptr<Decoder> open(std::unique_ptr<Source> src,
                                         std::string* err = nullptr);
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    Decoder(Decoder&&) noexcept;
    Decoder& operator=(Decoder&&) noexcept;

    int channels() const;
    int sample_rate() const;
    int64_t length_frames() const; // -1 se stream/desconhecido
    size_t read_frames(float* interleaved, size_t frames); // 0 = EOF
    bool seek_frame(int64_t frame);
    int64_t tell_frame() const;
    const char* format_name() const; // "ogg-vorbis", "mp3", "wav-pcm", ...

private:
    explicit Decoder(std::unique_ptr<detail::Impl> impl);
    std::unique_ptr<detail::Impl> impl_;
};

} // namespace hsdec

#ifndef HSDEC_NO_IMPLEMENTATION

#include <algorithm>
#include <cstdio>
#include <cstring>

#ifndef HSDEC_STB_VORBIS_INCLUDE
#define HSDEC_STB_VORBIS_INCLUDE "vendor/stb_vorbis.c"
#endif
#ifndef HSDEC_DR_MP3_INCLUDE
#define HSDEC_DR_MP3_INCLUDE "vendor/dr_mp3.h"
#endif
#ifndef HSDEC_DR_WAV_INCLUDE
#define HSDEC_DR_WAV_INCLUDE "vendor/dr_wav.h"
#endif

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif

#define STB_VORBIS_NO_STDIO
#include HSDEC_STB_VORBIS_INCLUDE
#undef STB_VORBIS_NO_STDIO
#undef CHECK // macro interna do stb_vorbis, não vazar p/ quem inclui

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include HSDEC_DR_MP3_INCLUDE
#undef DR_MP3_IMPLEMENTATION
#undef DR_MP3_NO_STDIO

#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include HSDEC_DR_WAV_INCLUDE
#undef DR_WAV_IMPLEMENTATION
#undef DR_WAV_NO_STDIO

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace hsdec {

// ---------------------------------------------------------------- Source(s)
Source::~Source() = default;

FileSource::FileSource(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    file_ = f;
    if (!f) return;
#if defined(_WIN32)
    if (_fseeki64(f, 0, SEEK_END) == 0) size_ = (int64_t)_ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
#else
    if (fseeko(f, 0, SEEK_END) == 0) size_ = (int64_t)ftello(f);
    fseeko(f, 0, SEEK_SET);
#endif
}
FileSource::~FileSource() {
    if (file_) std::fclose((std::FILE*)file_);
}
size_t FileSource::read(void* dst, size_t bytes) {
    if (!file_ || bytes == 0) return 0;
    return std::fread(dst, 1, bytes, (std::FILE*)file_);
}
bool FileSource::seek(int64_t pos) {
    if (!file_ || pos < 0) return false;
#if defined(_WIN32)
    return _fseeki64((std::FILE*)file_, pos, SEEK_SET) == 0;
#else
    return fseeko((std::FILE*)file_, (off_t)pos, SEEK_SET) == 0;
#endif
}
int64_t FileSource::tell() {
    if (!file_) return -1;
#if defined(_WIN32)
    return (int64_t)_ftelli64((std::FILE*)file_);
#else
    return (int64_t)ftello((std::FILE*)file_);
#endif
}
int64_t FileSource::size() { return size_; }

MemorySource::MemorySource(const void* data, size_t bytes, bool copy)
    : data_((const uint8_t*)data), bytes_(data ? bytes : 0) {
    if (copy && data && bytes) {
        owned_.assign((const uint8_t*)data, (const uint8_t*)data + bytes);
        data_ = owned_.data();
        bytes_ = owned_.size();
    }
}
size_t MemorySource::read(void* dst, size_t bytes) {
    if (!data_ || pos_ >= bytes_) return 0;
    size_t n = std::min(bytes, bytes_ - pos_);
    std::memcpy(dst, data_ + pos_, n);
    pos_ += n;
    return n;
}
bool MemorySource::seek(int64_t pos) {
    if (pos < 0 || (uint64_t)pos > (uint64_t)bytes_) return false;
    pos_ = (size_t)pos;
    return true;
}
int64_t MemorySource::tell() { return (int64_t)pos_; }
int64_t MemorySource::size() { return (int64_t)bytes_; }

CallbackSource::CallbackSource(ReadFn read, SeekFn seek, TellFn tell, SizeFn size)
    : read_(std::move(read)), seek_(std::move(seek)),
      tell_(std::move(tell)), size_(std::move(size)) {}
size_t CallbackSource::read(void* dst, size_t bytes) {
    if (!read_) return 0;
    size_t n = read_(dst, bytes);
    if (n > bytes) n = bytes;
    pos_ += (int64_t)n;
    return n;
}
bool CallbackSource::seek(int64_t pos) {
    if (!seek_ || pos < 0) return false;
    if (!seek_(pos)) return false;
    pos_ = pos;
    return true;
}
int64_t CallbackSource::tell() { return tell_ ? tell_() : pos_; }
int64_t CallbackSource::size() { return size_ ? size_() : -1; }

namespace detail {

// Fonte que serve primeiro um prefixo já lido (magic bytes) e depois a fonte
// real. Posições são lógicas (0 = início do fluxo).
struct PrefixSource : Source {
    std::unique_ptr<Source> inner;
    std::vector<uint8_t> prefix;
    int64_t pos = 0;
    bool seekable = false;
    bool inner_at_pos = true; // cursor da fonte real == pos (quando pos >= prefixo)

    PrefixSource(std::unique_ptr<Source> in, std::vector<uint8_t> pre, bool seekable_)
        : inner(std::move(in)), prefix(std::move(pre)), seekable(seekable_) {}

    size_t read(void* dst, size_t bytes) override {
        uint8_t* out = (uint8_t*)dst;
        size_t done = 0;
        if (pos < (int64_t)prefix.size()) {
            size_t n = std::min(bytes, prefix.size() - (size_t)pos);
            std::memcpy(out, prefix.data() + (size_t)pos, n);
            pos += (int64_t)n;
            done += n;
            if (done == bytes) return done;
        }
        if (!inner_at_pos) {
            if (!inner->seek(pos)) return done;
            inner_at_pos = true;
        }
        size_t n = inner->read(out + done, bytes - done);
        pos += (int64_t)n;
        done += n;
        return done;
    }
    bool seek(int64_t p) override {
        if (p < 0) return false;
        if (p == pos) return true;
        if (!seekable) return false;
        if (p < (int64_t)prefix.size()) {
            pos = p;
            inner_at_pos = false;
            return true;
        }
        if (!inner->seek(p)) return false;
        pos = p;
        inner_at_pos = true;
        return true;
    }
    int64_t tell() override { return pos; }
    int64_t size() override { return inner->size(); }
};

// Lê até encher ou EOF (contrato do dr_mp3/dr_wav: leitura curta = fim).
inline size_t read_full(Source* src, void* dst, size_t bytes) {
    uint8_t* out = (uint8_t*)dst;
    size_t done = 0;
    while (done < bytes) {
        size_t n = src->read(out + done, bytes - done);
        if (n == 0) break;
        done += n;
    }
    return done;
}

// Callbacks compartilhados dr_mp3/dr_wav (assinaturas idênticas em forma).
inline size_t cb_read(void* user, void* dst, size_t bytes) {
    return read_full((Source*)user, dst, bytes);
}
inline bool cb_seek_abs(Source* src, int offset, int origin) {
    // origin: 0=SET, 1=CUR, 2=END (mesma ordem nos dois dr_libs)
    int64_t target;
    if (origin == 0) target = offset;
    else if (origin == 1) {
        int64_t t = src->tell();
        if (t < 0) return false;
        target = t + offset;
    } else {
        int64_t s = src->size();
        if (s < 0) return false;
        target = s + offset;
    }
    if (target < 0) return false;
    return src->seek(target);
}
inline int cb_tell(void* user, int64_t* cursor) {
    int64_t t = ((Source*)user)->tell();
    if (t < 0) return 0;
    *cursor = t;
    return 1;
}

struct Impl {
    int channels = 0;
    int sample_rate = 0;
    int64_t length = -1;
    const char* fmt = "unknown";
    bool seekable = false;
    int64_t frame_pos = 0;
    std::vector<float> discard; // buffer reutilizado p/ seek p/ frente

    virtual ~Impl() = default;
    virtual size_t read(float* dst, size_t frames) = 0;
    virtual bool seek(int64_t frame) = 0;

    void init_discard() { discard.assign((size_t)8192 * (size_t)std::max(1, channels), 0.0f); }
    // Avança decodificando e descartando (exato). false se EOF antes.
    bool discard_forward(int64_t target) {
        while (frame_pos < target) {
            size_t want = (size_t)std::min<int64_t>(8192, target - frame_pos);
            if (read(discard.data(), want) == 0) return false;
        }
        return frame_pos == target;
    }
    bool seek_common(int64_t target) { // só frente / stream
        if (target < 0) return false;
        if (length >= 0 && target > length) return false;
        if (target == frame_pos) return true;
        if (target < frame_pos) return false;
        return discard_forward(target);
    }
};

// ------------------------------------------------------------------- Vorbis
struct VorbisImpl : Impl {
    std::unique_ptr<PrefixSource> src;
    stb_vorbis* v = nullptr;
    int64_t header_end = 0;   // bytes consumidos pelos headers
    std::vector<uint8_t> inbuf;
    size_t in_pos = 0;        // início dos dados não consumidos
    size_t in_end = 0;        // fim dos dados válidos em inbuf
    bool src_eof = false;
    bool eof = false;
    bool pos_unknown = false; // após resync, até o 1º frame dar o offset
    std::vector<float> pending; // frame decodificado aguardando consumo
    size_t pending_frames = 0;
    size_t pending_pos = 0;

    ~VorbisImpl() override { if (v) stb_vorbis_close(v); }

    // Alimenta o pushdata a partir da fonte até abrir. Fonte no início.
    bool open_stream(std::string* err) {
        inbuf.assign(64 * 1024, 0);
        in_pos = in_end = 0;
        src_eof = eof = false;
        pending_frames = pending_pos = 0;
        frame_pos = 0;
        pos_unknown = false;
        const size_t kHeaderCap = 32u * 1024 * 1024;
        for (;;) {
            if (in_end == inbuf.size()) {
                if (inbuf.size() >= kHeaderCap) {
                    if (err) *err = "cabeçalho Ogg Vorbis grande demais (>32 MiB)";
                    return false;
                }
                inbuf.resize(inbuf.size() * 2);
            }
            size_t n = src->read(inbuf.data() + in_end, inbuf.size() - in_end);
            if (n == 0) src_eof = true; else in_end += n;
            int consumed = 0, error = 0;
            stb_vorbis* nv = stb_vorbis_open_pushdata(inbuf.data(), (int)in_end,
                                                      &consumed, &error, nullptr);
            if (nv) {
                v = nv;
                header_end = consumed;
                in_pos = (size_t)consumed;
                stb_vorbis_info info = stb_vorbis_get_info(v);
                channels = info.channels;
                sample_rate = (int)info.sample_rate;
                pending.assign((size_t)std::max(8192, info.max_frame_size) *
                                   (size_t)std::max(1, channels), 0.0f);
                return channels > 0 && sample_rate > 0;
            }
            if (error != VORBIS_need_more_data) {
                if (err) *err = "Ogg Vorbis inválido/corrompido (stb_vorbis erro " +
                                std::to_string(error) + ")";
                return false;
            }
            if (src_eof) {
                if (err) *err = "Ogg Vorbis truncado nos cabeçalhos";
                return false;
            }
        }
    }

    // Length pela granule position da última página (fonte seekável).
    void probe_length() {
        length = -1;
        int64_t total = src->size();
        if (!seekable || total <= 0) return;
        int64_t tail = std::min<int64_t>(total, 256 * 1024);
        std::vector<uint8_t> buf((size_t)tail);
        if (!src->seek(total - tail)) return;
        size_t got = read_full(src.get(), buf.data(), (size_t)tail);
        // Procura "OggS" de trás para frente; granule != -1 e página íntegra.
        for (int64_t i = (int64_t)got - 27; i >= 0; --i) {
            if (std::memcmp(buf.data() + i, "OggS", 4) != 0) continue;
            if (buf[i + 4] != 0) continue; // versão
            int64_t granule;
            std::memcpy(&granule, buf.data() + i + 6, 8);
            if (granule < 0) continue;
            size_t nseg = buf[i + 26];
            if (i + 27 + (int64_t)nseg > (int64_t)got) continue;
            size_t page = 27 + nseg;
            for (size_t s = 0; s < nseg; ++s) page += buf[i + 27 + s];
            if (i + (int64_t)page > (int64_t)got) continue; // página cortada/junk
            length = granule;
            break;
        }
        // Volta para onde o pushdata parou de ler.
        src->seek((int64_t)in_end);
    }

    // Decodifica um frame para pending. false = EOF.
    bool fill_pending() {
        if (pending_pos < pending_frames) return true;
        if (eof) return false;
        pending_frames = pending_pos = 0;
        for (;;) {
            if (in_pos == in_end) {
                if (src_eof) { eof = true; return false; }
                in_pos = in_end = 0;
                size_t n = src->read(inbuf.data(), inbuf.size());
                if (n == 0) { src_eof = true; continue; }
                in_end = n;
            }
            int ch = 0, samples = 0;
            float** out = nullptr;
            int used = stb_vorbis_decode_frame_pushdata(
                v, inbuf.data() + in_pos, (int)(in_end - in_pos), &ch, &out, &samples);
            if (samples > 0) {
                in_pos += (size_t)used;
                if (pos_unknown) {
                    int64_t off = stb_vorbis_get_sample_offset64(v);
                    if (off >= samples) frame_pos = off - samples;
                    pos_unknown = false;
                }
                size_t need = (size_t)samples * (size_t)channels;
                if (pending.size() < need) pending.resize(need);
                for (int c = 0; c < channels; ++c)
                    for (int s = 0; s < samples; ++s)
                        pending[(size_t)s * channels + c] = out[c][s];
                pending_frames = (size_t)samples;
                pending_pos = 0;
                return true;
            }
            if (used > 0) { in_pos += (size_t)used; continue; }
            // used == 0: precisa de mais dados.
            if (src_eof) { eof = true; return false; }
            if (in_pos > 0) { // compacta o resto para a frente
                std::memmove(inbuf.data(), inbuf.data() + in_pos, in_end - in_pos);
                in_end -= in_pos;
                in_pos = 0;
            }
            if (in_end == inbuf.size()) {
                if (inbuf.size() >= 16u * 1024 * 1024) { eof = true; return false; }
                inbuf.resize(inbuf.size() * 2);
            }
            size_t n = src->read(inbuf.data() + in_end, inbuf.size() - in_end);
            if (n == 0) src_eof = true; else in_end += n;
        }
    }

    size_t read(float* dst, size_t frames) override {
        size_t done = 0;
        while (done < frames) {
            if (!fill_pending()) break;
            size_t n = std::min(frames - done, pending_frames - pending_pos);
            std::memcpy(dst + done * (size_t)channels,
                        pending.data() + pending_pos * (size_t)channels,
                        n * (size_t)channels * sizeof(float));
            pending_pos += n;
            frame_pos += (int64_t)n;
            done += n;
        }
        return done;
    }

    bool reopen_at_start(std::string* err) {
        if (v) { stb_vorbis_close(v); v = nullptr; }
        if (!src->seek(0)) return false;
        int64_t keep_length = length;
        if (!open_stream(err)) return false;
        length = keep_length;
        return true;
    }

    bool seek(int64_t target) override {
        if (target < 0) return false;
        if (length >= 0 && target > length) return false;
        if (target == frame_pos && !eof) return true;
        if (length >= 0 && target == length) {
            pending_frames = pending_pos = 0;
            eof = true;
            frame_pos = target;
            return true;
        }
        if (!seekable) return seek_common(target);
        // Pulinhos para frente: descarte exato preserva o estado do codec.
        if (target > frame_pos && target - frame_pos <= (int64_t)sample_rate * 2)
            return discard_forward(target);
        if (target == 0) return reopen_at_start(nullptr);
        int64_t total = src->size();
        if (total <= 0 || length <= 0) {
            // Seekável mas sem length/tamanho: volta ao início e descarta.
            if (!reopen_at_start(nullptr)) return false;
            return discard_forward(target);
        }
        double bytes_per_frame = (double)(total - header_end) / (double)length;
        int64_t est = header_end + (int64_t)(target * bytes_per_frame);
        est = std::max(header_end, std::min(est, total - 1));
        for (int iter = 0; iter < 64; ++iter) {
            if (!src->seek(est)) return false;
            stb_vorbis_flush_pushdata(v);
            in_pos = in_end = 0;
            pending_frames = pending_pos = 0;
            src_eof = eof = false;
            pos_unknown = true;
            if (!fill_pending()) {
                // Estimativa passou do fim: recua.
                if (est <= header_end) break;
                est = std::max(header_end, est - 64 * 1024);
                continue;
            }
            int64_t frame_start = frame_pos; // fill_pending resolveu o offset
            if (frame_start > target) {
                int64_t back = (int64_t)((frame_start - target) * bytes_per_frame) + 8192;
                if (est - back < header_end) {
                    if (!reopen_at_start(nullptr)) return false;
                    return discard_forward(target);
                }
                est -= back;
                continue;
            }
            return discard_forward(target);
        }
        if (!reopen_at_start(nullptr)) return false;
        return discard_forward(target);
    }
};

// ---------------------------------------------------------------------- MP3
struct Mp3Impl : Impl {
    std::unique_ptr<PrefixSource> src;
    drmp3 mp3{};
    bool inited = false;
    ~Mp3Impl() override { if (inited) drmp3_uninit(&mp3); }

    static size_t on_read(void* u, void* d, size_t b) { return cb_read(u, d, b); }
    static drmp3_bool32 on_seek(void* u, int off, drmp3_seek_origin o) {
        return cb_seek_abs((Source*)u, off, (int)o) ? DRMP3_TRUE : DRMP3_FALSE;
    }
    static drmp3_bool32 on_tell(void* u, drmp3_int64* c) {
        return cb_tell(u, (int64_t*)c) ? DRMP3_TRUE : DRMP3_FALSE;
    }

    bool open_stream(std::string* err) {
        // Sem seek de verdade, passar onSeek=NULL: o dr_mp3 então pula ID3v2
        // lendo/descartando em vez de tentar seek e falhar (stream de rede).
        drmp3_bool32 ok = drmp3_init(&mp3, on_read,
                                     seekable ? on_seek : nullptr,
                                     seekable ? on_tell : nullptr,
                                     nullptr, src.get(), nullptr);
        if (!ok) {
            if (err) *err = "MP3 inválido/corrompido (nenhum frame válido)";
            return false;
        }
        inited = true;
        channels = (int)mp3.channels;
        sample_rate = (int)mp3.sampleRate;
        if (mp3.totalPCMFrameCount != DRMP3_UINT64_MAX) {
            int64_t total = (int64_t)mp3.totalPCMFrameCount -
                            (int64_t)mp3.delayInPCMFrames -
                            (int64_t)mp3.paddingInPCMFrames;
            length = total > 0 ? total : -1;
        }
        return channels > 0 && sample_rate > 0;
    }
    size_t read(float* dst, size_t frames) override {
        size_t n = (size_t)drmp3_read_pcm_frames_f32(&mp3, frames, dst);
        frame_pos += (int64_t)n;
        return n;
    }
    bool seek(int64_t target) override {
        if (target < 0) return false;
        if (length >= 0 && target > length) return false;
        if (target == frame_pos) return true;
        if (!seekable) return seek_common(target);
        if (!drmp3_seek_to_pcm_frame(&mp3, (drmp3_uint64)target)) return false;
        frame_pos = target;
        return true;
    }
};

// ---------------------------------------------------------------------- WAV
struct WavImpl : Impl {
    std::unique_ptr<PrefixSource> src;
    drwav wav{};
    bool inited = false;
    ~WavImpl() override { if (inited) drwav_uninit(&wav); }

    static size_t on_read(void* u, void* d, size_t b) { return cb_read(u, d, b); }
    static drwav_bool32 on_seek(void* u, int off, drwav_seek_origin o) {
        return cb_seek_abs((Source*)u, off, (int)o) ? DRWAV_TRUE : DRWAV_FALSE;
    }
    static drwav_bool32 on_tell(void* u, drwav_int64* c) {
        return cb_tell(u, (int64_t*)c) ? DRWAV_TRUE : DRWAV_FALSE;
    }

    bool open_stream(bool aiff, std::string* err) {
        drwav_bool32 ok = drwav_init(&wav, on_read,
                                     seekable ? on_seek : nullptr,
                                     seekable ? on_tell : nullptr,
                                     src.get(), nullptr);
        if (!ok) {
            if (err) *err = aiff ? "AIFF inválido/corrompido"
                                 : "WAV inválido/corrompido";
            return false;
        }
        inited = true;
        channels = (int)wav.channels;
        sample_rate = (int)wav.sampleRate;
        if (wav.totalPCMFrameCount < (drwav_uint64)INT64_MAX)
            length = (int64_t)wav.totalPCMFrameCount;
        if (aiff) fmt = "aiff";
        else if (wav.translatedFormatTag == DR_WAVE_FORMAT_IEEE_FLOAT) fmt = "wav-float";
        else if (wav.translatedFormatTag == DR_WAVE_FORMAT_ADPCM ||
                 wav.translatedFormatTag == DR_WAVE_FORMAT_DVI_ADPCM) fmt = "wav-adpcm";
        else if (wav.translatedFormatTag == DR_WAVE_FORMAT_ALAW) fmt = "wav-alaw";
        else if (wav.translatedFormatTag == DR_WAVE_FORMAT_MULAW) fmt = "wav-mulaw";
        else fmt = "wav-pcm";
        return channels > 0 && sample_rate > 0;
    }
    size_t read(float* dst, size_t frames) override {
        size_t n = (size_t)drwav_read_pcm_frames_f32(&wav, frames, dst);
        frame_pos += (int64_t)n;
        return n;
    }
    bool seek(int64_t target) override {
        if (target < 0) return false;
        if (length >= 0 && target > length) return false;
        if (target == frame_pos) return true;
        if (!seekable) return seek_common(target);
        if (!drwav_seek_to_pcm_frame(&wav, (drwav_uint64)target)) return false;
        frame_pos = target;
        return true;
    }
};

inline bool starts_with(const uint8_t* p, size_t n, const char* s) {
    size_t m = std::strlen(s);
    return n >= m && std::memcmp(p, s, m) == 0;
}
inline bool is_mp3_frame_sync(const uint8_t* p, size_t n) {
    if (n < 3 || p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
    int version = (p[1] >> 3) & 3;   // 1 = reservado
    int layer = (p[1] >> 1) & 3;     // 0 = reservado
    int bitrate = (p[2] >> 4) & 15;  // 0=free, 15=inválido
    int rate = (p[2] >> 2) & 3;      // 3 = inválido
    return version != 1 && layer != 0 && bitrate != 0 && bitrate != 15 && rate != 3;
}

} // namespace detail

// ------------------------------------------------------------------ Decoder
Decoder::Decoder(std::unique_ptr<detail::Impl> impl) : impl_(std::move(impl)) {}
Decoder::~Decoder() = default;
Decoder::Decoder(Decoder&&) noexcept = default;
Decoder& Decoder::operator=(Decoder&&) noexcept = default;
int Decoder::channels() const { return impl_ ? impl_->channels : 0; }
int Decoder::sample_rate() const { return impl_ ? impl_->sample_rate : 0; }
int64_t Decoder::length_frames() const { return impl_ ? impl_->length : -1; }
const char* Decoder::format_name() const { return impl_ ? impl_->fmt : "unknown"; }
int64_t Decoder::tell_frame() const { return impl_ ? impl_->frame_pos : 0; }
size_t Decoder::read_frames(float* interleaved, size_t frames) {
    if (!impl_ || !interleaved || frames == 0) return 0;
    return impl_->read(interleaved, frames);
}
bool Decoder::seek_frame(int64_t frame) {
    if (!impl_) return false;
    return impl_->seek(frame);
}

std::unique_ptr<Decoder> Decoder::open(std::unique_ptr<Source> src, std::string* err) {
    auto fail = [&](const std::string& msg) -> std::unique_ptr<Decoder> {
        if (err) *err = msg;
        return nullptr;
    };
    if (!src) return fail("fonte nula");
    // Seekável? Probe sem mover (seek para a posição atual / início).
    int64_t t = src->tell();
    bool seekable = src->seek(t >= 0 ? t : 0);
    // Prefixo p/ magic bytes (máx. necessário: página Ogg 27+255+8).
    std::vector<uint8_t> prefix;
    prefix.resize(1024);
    size_t got = 0;
    while (got < prefix.size()) {
        size_t n = src->read(prefix.data() + got, prefix.size() - got);
        if (n == 0) break;
        got += n;
    }
    prefix.resize(got);
    if (got < 4) return fail("fonte vazia ou curta demais");
    const uint8_t* p = prefix.data();

    auto make_src = [&]() {
        return std::make_unique<detail::PrefixSource>(std::move(src), prefix, seekable);
    };

    // Ogg (Vorbis / Opus / outro codec)
    if (detail::starts_with(p, got, "OggS")) {
        if (got < 28) return fail("Ogg truncado");
        size_t packet = 27 + p[26];
        if (packet + 8 > got) return fail("Ogg truncado na primeira página");
        if (std::memcmp(p + packet, "\x01vorbis", 7) == 0) {
            auto impl = std::make_unique<detail::VorbisImpl>();
            impl->src = make_src();
            impl->seekable = seekable;
            impl->fmt = "ogg-vorbis";
            if (!impl->open_stream(err)) return nullptr;
            impl->probe_length();
            impl->init_discard();
            return std::unique_ptr<Decoder>(new Decoder(std::move(impl)));
        }
        if (std::memcmp(p + packet, "OpusHead", 8) == 0)
            return fail("Ogg Opus não suportado nesta versão da HS Sound "
                        "(sem libopus embutida); converta para Ogg Vorbis/MP3/WAV");
        return fail("Ogg com codec não suportado (só Vorbis)");
    }
    // WAV / AIFF
    bool wav = (detail::starts_with(p, got, "RIFF") ||
                detail::starts_with(p, got, "RIFX") ||
                detail::starts_with(p, got, "RF64")) &&
               got >= 12 && std::memcmp(p + 8, "WAVE", 4) == 0;
    bool aiff = detail::starts_with(p, got, "FORM") && got >= 12 &&
                (std::memcmp(p + 8, "AIFF", 4) == 0 ||
                 std::memcmp(p + 8, "AIFC", 4) == 0);
    if (wav || aiff) {
        auto impl = std::make_unique<detail::WavImpl>();
        impl->src = make_src();
        impl->seekable = seekable;
        if (!impl->open_stream(aiff, err)) return nullptr;
        impl->init_discard();
        return std::unique_ptr<Decoder>(new Decoder(std::move(impl)));
    }
    // MP3 (ID3v2 ou frame sync)
    if (detail::starts_with(p, got, "ID3") || detail::is_mp3_frame_sync(p, got)) {
        auto impl = std::make_unique<detail::Mp3Impl>();
        impl->src = make_src();
        impl->seekable = seekable;
        impl->fmt = "mp3";
        if (!impl->open_stream(err)) return nullptr;
        impl->init_discard();
        return std::unique_ptr<Decoder>(new Decoder(std::move(impl)));
    }
    if (detail::starts_with(p, got, "fLaC"))
        return fail("FLAC não suportado nesta versão da HS Sound");
    return fail("formato não reconhecido pelos magic bytes "
                "(suportados: Ogg Vorbis, MP3, WAV/AIFF)");
}

} // namespace hsdec

#endif // HSDEC_NO_IMPLEMENTATION
#endif // HS_DECODE_H
