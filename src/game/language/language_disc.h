#ifndef DISRUPTOR_LANGUAGE_DISC_H
#define DISRUPTOR_LANGUAGE_DISC_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace disruptor {

constexpr uint32_t kRawSector = 2352;
constexpr uint32_t kSectorData = 2048;
constexpr uint32_t kHintBytes = 0x5000;  /* a level's hint, 320 by 32 in 16 bits: what the US code loads of it */
constexpr uint32_t kTallHintBytes = 0xA000;  /* one twice as tall, as the Japanese disc has them */
constexpr uint32_t kMovies = 20;  /* the entries of each movie table */
constexpr uint32_t kMissions = 16;  /* the entries of the table of briefing waits */

/* The WAD directory and the first three movie tables remain in the retail game's saved RAM. */
inline constexpr size_t kWadTableBytes = 405u * 4u, kMovieTableBytes = 3u * kMovies * 2u;
inline constexpr uint32_t kWadTableRam = 0x75848u, kMovieTableRam = 0x5701Cu;

struct DiscLayout {
    std::array<uint8_t, kWadTableBytes> wad{};
    std::array<uint8_t, kMovieTableBytes> movies{};
};

bool matches_disc_layout(const DiscLayout &layout, const uint8_t *ram, size_t size);

class DiscImage {
  public:
    virtual ~DiscImage() = default;
    virtual bool raw_sector(uint32_t lba, uint8_t *raw) = 0;
    virtual uint32_t sectors() = 0;
};

struct KnownDisc {
    const char *language;  /* in English, as a launcher lists it */
    bool words;  /* its menus and texts are laid out too, and not only its movies, speech and hints */
};

/* Which of the known discs this is, by its boot file alone: whether it fits the US disc is for LanguageDisc::build to say. */
bool known_disc(DiscImage &other, KnownDisc &known);
bool read_disc_layout(DiscImage &home, DiscLayout &layout);

/* `bytes` bytes from `at` in the piece of WAD.IN that entry `index` of its table starts. False when the disc has no
 * such piece, when the bytes run past the piece's end, where the next piece starts, or when the disc reads short. */
bool wad_piece_bytes(DiscImage &disc, uint32_t index, uint32_t at, uint32_t bytes, std::vector<uint8_t> &out);

/* The US disc with another region's movies, speech and words laid over it, sector by sector. */
class LanguageDisc {
  public:
    /* False, with the reason, when the other disc is not one of the known ones or does not fit the US disc. */
    bool build(DiscImage &home, DiscImage &other, std::string &why);
    bool raw_sector(uint32_t lba, uint8_t *raw);
    uint32_t sectors() const { return sectors_; }
    /* The words of the other executable for the strings of the US one, as disruptor_language_load_pack takes them. */
    const std::vector<uint8_t> &pack() const { return pack_; }
    /* Whether the hints laid out are twice as tall as the US code shows without help. */
    bool tall_hints() const { return tall_hints_; }
    /* The language of the disc laid out, as KnownDisc names it: empty until build succeeds. */
    const char *language() const { return language_; }
    /* The frame number each movie's sound starts on in the other disc's player, 0 for its first frame. */
    const std::array<int16_t, kMovies> &sound_starts() const { return sound_starts_; }
    /* The VBlanks of this build each mission's briefing plays in the other disc's player before its mission starts. */
    const std::array<int16_t, kMissions> &briefing_waits() const { return briefing_waits_; }
    const DiscLayout &layout() const { return layout_; }

  private:
    struct Run {
        uint32_t first;
        uint32_t count;
        bool from_other;
        uint32_t source;
    };

    void add(bool from_other, uint32_t source, uint32_t count);
    void set_data(uint32_t lba, const uint8_t *data);

    DiscImage *home_ = nullptr;
    DiscImage *other_ = nullptr;
    std::vector<Run> runs_;
    std::unordered_map<uint32_t, std::vector<uint8_t>> data_;
    std::vector<uint8_t> pack_;
    uint32_t sectors_ = 0;
    bool tall_hints_ = false;
    const char *language_ = "";
    std::array<int16_t, kMovies> sound_starts_{};
    std::array<int16_t, kMissions> briefing_waits_{};
    DiscLayout layout_;
};

}  // namespace disruptor

#endif
