// Lyra — медиа-клавиши и плашка Windows для звука/видео со страниц (YouTube, музыка).
#pragma once

#include "common/Platform.h"

struct Tab;

// The tab that plays (or last played) sound is the "media tab": its title, artist and cover
// (from the page's Media Session, otherwise the page title) appear in Windows' media flyout
// (volume keys, lock screen), and the keyboard's play/pause, next and previous keys control it.
void MediaControlsInit();            // after AdBlockInit (the shared user content controller) and g_hWnd
void MediaControlsShutdown();
void MediaControlsTick();            // main timer
void MediaControlsButton(WPARAM button);   // WM_APP_MEDIA
void MediaControlsAudioChanged();    // a page started or stopped playing sound
void MediaToggleMute(int index);     // the speaker on a tab
constexpr int kMaxTabVolume = 300;   // per cent; above 100 the engine amplifies and keeps the peaks from clipping
void MediaSetVolume(Tab& t, int percent);

// Camera, microphone and screen capture. While a page captures, its tab shows a red icon in the
// speaker's place; a click on it opens a menu that stops each kind.
enum : unsigned { kCaptureMicrophone = 1, kCaptureCamera = 2, kCaptureScreen = 4 };
unsigned MediaCaptureOf(WKPageRef page);           // kCapture* bits from WebKit's media state
const wchar_t* MediaCaptureGlyph(unsigned capture);   // the icon for the most visible kind
std::wstring MediaCaptureText(unsigned capture);   // "Sharing the screen", "Using the camera and microphone"...
void MediaCaptureMenu(int index, POINT screen);    // the tab's red icon was clicked
