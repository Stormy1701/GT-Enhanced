// Remade course preview videos for the redrawn course screen.
//
// The course select's right panel plays a 160x80 video streamed from
// STREAM.DAT (GTOS 0x80018B3C starts it, frames land at VRAM 448,128). A
// remake rendered by the recomp itself (tools/course_preview.py: the same
// shots and camera angles, captured at 1440p) is an H.264 file
// hd/preview_<course>.mp4 named after the course's COURSE.DAT name
// (testline, mountain, ...). It is decoded with Media Foundation on a worker
// thread and plays from the start, looping, each time the course is shown;
// when the file is missing or cannot be decoded the game's own video stays.
#pragma once
#include <string>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

class PreviewVideo {
public:
    void init(ID3D11Device* dev, ID3D11DeviceContext* ctx, const std::string& dir);
    ~PreviewVideo();
    // The current frame of `course`'s remade preview, or null (none / not
    // decoded yet). Called once per presented frame while it is on screen; a
    // new course, or a gap of a few frames, starts it from the beginning.
    ID3D11ShaderResourceView* frame(const std::string& course);
    // Whether a remade preview exists for `course`.
    bool has(const std::string& course);

private:
    struct Impl;
    Impl* p = nullptr;
};
