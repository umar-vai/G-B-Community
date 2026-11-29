/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Downloader {

// Makes sure the downloader's helper programs exist on this PC and stay
// current, without the user doing anything:
//  - yt-dlp.exe (github.com/yt-dlp/yt-dlp, checked against SHA2-256SUMS),
//    updated once a day with its own verified "yt-dlp -U";
//  - deno.exe (github.com/denoland/deno), which yt-dlp needs for YouTube;
//  - ffmpeg.exe + ffprobe.exe (gyan.dev "release essentials" build), for
//    merging video and audio and MP3.
// Missing ones are downloaded into %LocalAppData%\GB\engine. The installer
// ships them already, so this is mostly for updates and repairs.
// Called once per window; runs one setup at a time.
void EnsureEngine(not_null<Window::SessionController*> controller);

} // namespace GB::Downloader
