// The Jukebox: race music from the European and Japanese discs (jukebox.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

enum MusicRegion { MR_USA, MR_EUROPE, MR_JAPAN, MR_COUNT };

struct JukeboxSong {
    int region;          // MusicRegion
    int number;          // 1.. within its disc
    std::string id;      // "us1", "eu4", "jp10": as kept in the playlist
    std::string name;    // "Europe Track 4"
};

const char* music_region_name(int region);        // "USA", "Europe", "Japan"
const char* music_region_key(int region);         // "us", "eu", "jp" (jukebox.mode, ids)

// Which region's Gran Turismo disc an image is (MR_*), or -1 with *why set:
// not readable, not Gran Turismo, or no music table.
int music_disc_region(const std::string& path, std::string* why);
// [game] disc_eu / disc_jp: the ini key of an extra disc's path.
const char* music_disc_key(int region);
// Opens (again) the extra discs named in the ini.
void jukebox_load_discs();
bool jukebox_region_installed(int region);
// An extra disc as the Options page shows it: "Added", "Not Added", "Can't Be Read", "Wrong Disc".
std::string jukebox_disc_status(int region);
// Every song of the installed discs, USA first.
const std::vector<JukeboxSong>& jukebox_songs();

// The CD drive's sectors from the jukebox's region past the end of the disc:
// false for an ordinary sector (read it from the disc).
bool jukebox_read(uint32_t lba, uint8_t* raw2352);

// Hearing a song on the Jukebox page: Cross on its row plays it (again: stops).
void jukebox_preview(const std::string& id);     // play this song, or stop it if it is the one playing
void jukebox_preview_stop();
std::string jukebox_previewing();                // the song's id, or ""
void jukebox_preview_mix(int16_t* out, int frames);   // spu.cpp: added to the output (44.1 kHz stereo)
// The game's own XA music held where it is (the CD drive stops reading it and
// its buffered sound waits) while songs are heard on the Jukebox page.
void jukebox_hold_game_music(bool hold);
bool jukebox_game_music_held();
