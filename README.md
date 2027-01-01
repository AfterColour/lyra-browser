<p align="center"><img src="art/lyra-icon-256.png" width="128" alt=""></p>

<h1 align="center">Lyra</h1>
<p align="center">A calm web browser for Windows, built on its own WebKit engine.<br>
Спокойный браузер для Windows на собственном движке WebKit.</p>

<p align="center"><a href="https://github.com/AfterColour/lyra-browser/releases/latest/download/LyraSetup.exe"><b>Download for Windows</b></a>
 &nbsp;·&nbsp; <a href="https://aftercolour.github.io/lyra-browser/">Website</a>
 &nbsp;·&nbsp; <a href="https://github.com/AfterColour/lyra-browser/releases">All versions</a>
 &nbsp;·&nbsp; <a href="https://github.com/AfterColour/lyra-browser-android">Lyra for Android</a></p>

<p align="center"><picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/shots/win-dark.webp">
  <img src="docs/shots/win-light.webp" width="860" alt="The start page of Lyra: the clock, a search field and favorites over a drawn star chart">
</picture></p>

Lyra is neither Chromium nor Firefox: its engine is WebKit, rebuilt for Windows, with video
through GStreamer. It blocks ads and trackers from the first start, installs extensions from both
the Chrome Web Store and Firefox Add-ons, and updates itself in the background.

## What is inside

<table>
<tr>
<td width="50%"><img src="docs/shots/win-overview.webp" alt="Open tabs as a grid of small pages"><br>
<b>All tabs at a glance.</b> Search them, move them, put them into groups.</td>
<td width="50%"><img src="docs/shots/win-split.webp" alt="Two sites side by side, with the tabs in a column on the left"><br>
<b>Two pages side by side.</b> Here with the tabs down the side; there are six layouts.</td>
</tr>
<tr>
<td><img src="docs/shots/win-vpn.webp" alt="The VPN panel, connected to a server in Amsterdam"><br>
<b>A VPN for the browser.</b> Add a WireGuard file of a service you choose. When the connection is lost, nothing goes around it.</td>
<td align="center"><img src="docs/shots/android-start.webp" width="30%" alt="Lyra for Android: the start page">
<img src="docs/shots/android-page.webp" width="30%" alt="Lyra for Android: a page with the address bar at the bottom">
<img src="docs/shots/android-tabs.webp" width="30%" alt="Lyra for Android: open tabs"><br>
<b>The same on your phone.</b> <a href="https://github.com/AfterColour/lyra-browser-android">Lyra for Android</a> syncs with this one.</td>
</tr>
</table>

<p align="center"><picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/shots/first-look-dark.webp">
  <img src="docs/shots/first-look-light.webp" width="860" alt="The welcome of the first start: theme, colour and toolbar size, with a small Lyra beside them that changes with every answer">
</picture><br>
<b>A few questions at the first start.</b> Each answer changes the window at once. Skip all is in the corner, and everything can be changed later in Settings.</p>

**Tabs and windows.** Several full windows with tabs you drag between them, workspaces, groups and
stacks, profiles for work and home. Tabs you have not opened for a while fall asleep and give their
memory back. A site can also become an app, with a window and an icon of its own.

**Looks.** Light and dark, accent colours, toolbar sizes, widgets on the start page, wallpapers and
glass. Themes from themes.vivaldi.net work, and any site can get your own colours and font.

**Privacy.** Content from other sites gets no cookies unless you allow it, fingerprints drawn from
graphics and sound differ from site to site, and tracking parameters are removed from links. Sites
can be told another place, time zone and language. Every part of the engine runs in a sandbox.

**Sync.** Bookmarks, open tabs, history, settings and passwords travel encrypted through your own
Google Drive, WebDAV server or cloud folder. There is no Lyra account and no Lyra server.

**Everyday tools.** A command palette (Ctrl+K), a reader view that can read aloud, page translation,
PDFs in the tab, picture in picture, video volume up to 300%, web panels in the sidebar, gestures,
calls and screen sharing. History, bookmarks and passwords can be imported from the browser you used
before. Passwords and passkeys stay encrypted on the computer or in Bitwarden or Proton Pass, with
sign-in by Windows Hello. Sites with protected video (DRM), Netflix for example, can open in
Microsoft Edge WebView2 inside a Lyra tab if you agree.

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
