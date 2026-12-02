# HD movies catalog

`manifest.toml` in this directory is the launcher's permanent catalog for optional HD media in the current repository. The catalog is created only when a verified pack of authorized replacement media has been published.

Publish the media assets in a dedicated `hd-movies-v<version>` release, leaving the game's Latest release unchanged. After checking the published file sizes and SHA-256 digests, publish the identical manifest here on main. Increment the media version for every changed pack. Keep the game and its update-feed assets in their own releases.

See [HD movies](../docs/HD_MOVIES.md) for the manifest format and playback requirements. Do not store video files or game data in this directory.
