# Optional HD movies

The player can install, update, repair and remove the optional pack on the launcher's Movies page. Its switch applies on the next game launch. The Movie filter remains visible but cannot be changed while the installed HD pack is enabled. Original disc audio, movie timing, skip handling and the Fill the screen option remain in use. An unavailable or incompatible replacement uses the native picture.

## Playback component

Build the separate video decoder with `sh tools/build_hd_codec.sh windows-x64` or `sh tools/build_hd_codec.sh linux-x64` from a Linux build environment. Windows needs the x64 MinGW-w64 Win32-thread cross compiler. Both builds need make, NASM, Meson, Ninja, pkg-config, curl, tar and a C compiler. Linux needs patchelf. The launcher on Linux uses the system libcurl at runtime and needs the development headers when built.

The script builds pinned FFmpeg and dav1d releases with only MP4 demuxing, H.264 and AV1 decoding and pixel conversion. It produces `build/hd-codec/<platform>/hd-codec` and a separate corresponding-source archive. CMake stages the binaries beside the game. `DISRUPTOR_HD_CODEC_DIR` can name another trusted build of the component. The release packager includes only these libraries and notices in the program, and uploads their corresponding source as a separate release asset. No video data or FFmpeg executable joins the game package.

The game opens the component only from its own program directory. Downloaded media never contains executable code. The component uses a bounded frame queue and the guest's actual stream frame number. The decoder accepts one video stream with exact dimensions, frame count and frame rate. A replacement does not become a source of guest time or audio.

A replacement for the selected language takes priority. The full US movie timelines can also be used with the Japanese, French and German discs without additional downloads. Japanese stream frames correspond one to one. The PAL streams use a verified frame-rate conversion and per-movie offsets, with a direct mapping for movie 0. Intro pictures from the US disc remain in use regardless of language. Incomplete or differently timed US movies fall back to the original picture unless a corresponding localized asset exists.

## Preparing an authorized pack

Only publish content you have the rights to distribute. Use a dedicated media release tag in the game's existing GitHub repository. The media files are already compressed. Serve them individually instead of recompressing them into a solid archive.

Prepare video-only CFR MP4 files in AV1 or H.264, with a 25 or 30 FPS timeline matching the selected original stream. The container time base must distinguish every frame, with nearest-tick, half-up presentation timestamps. Use square pixels and 4:3 or wider active pictures, up to 1920×1440, without display rotation or other transforms. Supply 4:3 PNG stills, up to 2880×2160, for the three optional intro slots. Their native fades remain in effect.

Names are deterministic: `movie-English-3.mp4`, `intro-all-0.png`. The movie ID range is 0–19 and the intro ID range is 0–2. Movie languages are English, French, German or Japanese. An intro can additionally use `all` if it is valid for every language. Movies without a matching or verified shared replacement use the original. Do not reuse a localized picture timeline without verifying its correspondence to that disc.

Supply a TOML timeline with the native frame number corresponding to the first frame of each prepared video:

```toml
[first_frame]
"movie-English-3.mp4" = 2
```

The example number is illustrative. Run `python tools/hd_movie_manifest.py <media-directory> 1.0.0 --timeline <timeline.toml>` to inventory the files. The tool needs ffprobe only on the authoring machine. It records the exact size, SHA-256, dimensions, codec, frame count and first-frame mapping in `manifest.toml`. It does not encode, copy or upload media.

Publish authorized files and `manifest.toml` under the immutable tag `hd-movies-v1.0.0` in `RecompTeam/DisruptorRecomp`. Do not mark a media release as Latest or include the game's `releases.*.json` update feeds. Verify the published assets against their manifest before copying the same manifest to `hd-movies/manifest.toml` on main.

The launcher reads that file from `https://raw.githubusercontent.com/RecompTeam/DisruptorRecomp/main/hd-movies/manifest.toml` by default. It resolves media assets using the versioned release tag, regardless of which game release is Latest. Increment the media version when any file changes, then publish the new release before updating the catalog. The Download action remains unavailable until the first catalog is published. `DISRUPTOR_HD_CATALOG_URL` can override the default with a trusted release catalog.

Velopack 1.2.161 considers the first ten GitHub releases and skips those without its channel feed. Keep at least one program release among those ten. A media-only release does not replace the game's update feed.

## Storage and failure handling

Installed games, portable copies and AppImages use their existing user data directory. Within `hd-movies`, downloads are staged by manifest digest. Incomplete files use `.part`, with the server's strong ETag saved separately. Range responses must match the requested starting byte and expected total. A full response to a resume request replaces the partial file. A rejected, encoded or inconsistent range restarts that file. Each HTTP request has a five-minute deadline, including receipt of headers and the body. Exact size and SHA-256 are checked before an entire generation is activated.

The active pointer and catalog cache are replaced atomically. A failed update leaves the installed generation in place. A shared playback lease prevents removal of a generation that the game may still read. A separate writer lock excludes simultaneous catalog and installation changes. Partial writes use regular files verified on their opened handles, without following links. Pausing or closing the launcher retains partial files. Play is unavailable during active downloads, verification and removal. Paused downloads do not prevent playback. Abandoned downloads can be discarded after a catalog change. Files can be repaired individually. Removal is limited to the media store and leaves saves, disc images and other settings intact.

The development launcher can use a loopback HTTP catalog via `PSX_DISRUPTOR_HD_PACK_CATALOG`. Tests cover interrupted downloads, resume after a launcher restart, invalid ranges, a full reply to a range request, corrupt files, the old-pack fallback and both real decoders on synthetic clips. The remote catalog is intentionally not populated by the test or build process.
