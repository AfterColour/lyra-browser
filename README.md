<p align="center"><img src="art/lyra-icon-256.png" width="128" alt=""></p>

<h1 align="center">Lyra</h1>
<p align="center">A calm web browser for Windows, built on its own WebKit engine.<br>
Спокойный браузер для Windows на собственном движке WebKit.</p>

<p align="center"><a href="https://github.com/AfterColour/lyra-browser/releases/latest/download/LyraSetup.exe"><b>Download for Windows</b></a>
 &nbsp;·&nbsp; <a href="https://aftercolour.github.io/lyra-browser/">Website</a>
 &nbsp;·&nbsp; <a href="https://github.com/AfterColour/lyra-browser/releases">All versions</a>
 &nbsp;·&nbsp; <a href="https://github.com/AfterColour/lyra-browser-android">Lyra for Android</a></p>

<p align="center"><img src="docs/shots/dark-compact-open.webp" width="860" alt="Lyra with the start page open"></p>

Lyra is neither Chromium nor Firefox: its engine is WebKit, rebuilt for Windows, with video
through GStreamer. It blocks ads and trackers from the first start, installs extensions from both
the Chrome Web Store and Firefox Add-ons, and updates itself in the background.

## What is inside

**Tabs and windows**
- Tabs next to the address, in a row of their own or down the side; a sidebar on the left, on the
  right or switched off, with bookmarks, history, notes and web panels (any site, Telegram for example)
- Several full windows, each with its own tabs, sidebar and workspace; tabs move between them by dragging
- Split view, pinned tabs, tab groups, workspaces and stacks; tabs you have not opened for a while
  fall asleep and give their memory back
- Profiles: windows for work and home, each with its own history, passwords and logins

**Looks**
- Light and dark, eight accent colours, three toolbar sizes, a bookmarks bar
- A start page with widgets you arrange yourself (favorites, notes, to-do, weather and more),
  adjustable glass and built-in wallpapers, among them a night sky in light and dark
- Tabs, toolbar and sidebar that let the desktop (Mica) or the start page wallpaper show through
- Themes from themes.vivaldi.net, and a dark version of any site

**Privacy**
- Ad and tracker blocking, YouTube ads included; tracking parameters removed from links
- Protection from tracking: content from other sites gets no cookies unless you allow it, and
  fingerprints drawn from graphics and sound differ from site to site
- A VPN for the browser: add a WireGuard file of a service you choose; when the connection is lost, nothing
  goes around it. Sites can be told another place, time zone and language
- Private tabs; passwords and passkeys kept encrypted on the computer or in Bitwarden or Proton
  Pass, sign-in with Windows Hello
- Every part of the engine runs in a sandbox: pages in an AppContainer, graphics and network in
  processes of their own

**Everyday tools**
- Sync of bookmarks, open tabs, history, settings and passwords with your other computers and [Lyra for Android](https://github.com/AfterColour/lyra-browser-android),
  encrypted, through your own Google Drive, WebDAV server or cloud folder
- Extensions from the Chrome Web Store and Firefox Add-ons ("Add to Lyra" on their pages)
- Command palette (Ctrl+K), search keywords, a calculator in the address bar
- Reader view that can read the page aloud, page translation, PDFs in the tab, picture in picture,
  video speed, link preview, screenshots, a QR code for the page
- Mouse and touchpad gestures; history import from the browser you used before
- Smooth video with hardware decoding (Direct3D 11), WebRTC calls and screen sharing
- Sites with protected video (DRM), Netflix for example: if you agree, Microsoft Edge WebView2 shows them
  inside a Lyra tab, with a badge that says so

## Requirements

Windows 10 or 11, 64-bit. The installer is small and needs no administrator rights. Lyra's
interface comes in English, Russian, Ukrainian, German, French, Spanish, Portuguese, Italian,
Polish, Turkish, Japanese and Chinese; spell checking uses the dictionaries installed in Windows.

## Support

If you like Lyra, you can support it on [GitHub Sponsors](https://github.com/sponsors/AfterColour) (other ways: [SUPPORT.md](SUPPORT.md)).
Bugs and ideas: [Issues](https://github.com/AfterColour/lyra-browser/issues). Vulnerabilities: [SECURITY.md](SECURITY.md).
How we talk to each other: [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).

## Source and license

Lyra's own code is in this repository under the [PolyForm Shield License 1.0.0](LICENSE.md): you
may use it for any purpose, read it, change it and share it, but not to make a product that
competes with Lyra.

The WebKit engine with Lyra's changes is open source (LGPL / BSD) at
[AfterColour/lyra-webkit](https://github.com/AfterColour/lyra-webkit). Every release also carries
the source of the LGPL libraries it ships; see `THIRD_PARTY_NOTICES.txt` in the installed folder.

The name "Lyra" and the logo have their own rules: [TRADEMARKS.md](TRADEMARKS.md). Contributions
come with the terms in [CONTRIBUTING.md](CONTRIBUTING.md). What Lyra sends where: [PRIVACY.md](PRIVACY.md).

## Building

Lyra builds against the engine in `C:\WebKit\WebKit` (`build-webkit-gst.bat`), then:

```
python tools\get-webview2.py       once: the WebView2 loader, for sites with protected video
build.bat                         Lyra into run\
python tools\make-installer.py    dist\LyraSetup.exe
release.bat                       publish a version on GitHub
```

Source layout: [src/README.md](src/README.md).
