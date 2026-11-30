// Lyra - playback speed of videos and audio on pages.
//
// [ and ] (the keys right of P, whatever the keyboard layout) slow down and speed up the playing
// video, with a short "1.5x" badge over it; the context menu over a video has a Speed submenu.
// A speed chosen on a page stays for the next video of that page (a playlist, the next episode).
#pragma once
#include <functional>
#include <string>

struct Tab;

void VideoSpeedInit();                                   // after AdBlockInit (the shared user content controller)

extern const double kVideoSpeeds[];                      // the submenu's speeds
extern const int kVideoSpeedCount;

// The speed of the media element at mediaUrl (or the page's main one); done(rate) on the main
// thread, 1 when the page does not answer.
void VideoSpeedQuery(Tab& t, const std::wstring& mediaUrl, std::function<void(double)> done);
void VideoSpeedSet(Tab& t, const std::wstring& mediaUrl, double rate);
std::wstring VideoSpeedLabel(double rate);               // "1.5×", "Normal" for 1
