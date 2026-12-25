# Privacy Policy for RE-MOCT

**Last Updated:** December 24, 2026

Your privacy is a priority. RE-MOCT is a local-first, terminal-based application: it runs on your machine, plays your files, and stores its data on disk. The developer operates **no servers** and collects **no data** from you.

However, RE-MOCT is not an offline-only application. Several of its features - metadata lookup, internet radio, scrobbling, and Discord presence - work by contacting third-party services. This policy explains exactly what is sent, to whom, and when.

## 1. What the Developer Collects

**Nothing.** RE-MOCT contains no telemetry. It does not track your usage patterns, keystrokes, listening history, or preferences, and it transmits nothing to the developer or to any analytics service. There is no "phone home."

## 2. Local Data

All of your audio files, playlists, ripped tracks, and configuration stay on your local machine. RE-MOCT only reads the directories you explicitly point it at for playback and ripping; it does not scan the rest of your file system.

Configuration - including recent/favorite tracks and the credentials described in Section 4 - is stored in a single file:

- **Windows:** `%APPDATA%\RE-MOCT\remoct.conf`
- **Linux:** `~/.config/RE-MOCT/remoct.conf`

RE-MOCT also keeps a diagnostic log on your machine, one file a day for the last few days: in your temporary folder on Windows (`%TEMP%`), in `~/.local/state/re-moct/` on Linux. It holds the addresses of the stations you open as they are, so an address with a login or a personal key in it appears there. The log is never sent anywhere. Look through it before you share it.

## 3. Third-Party Network Services

RE-MOCT contacts external services to provide specific features. These requests are made **as a result of actions you take** (identifying a disc, ripping, tuning a station, enabling scrobbling) - they are not background activity. The relevant services are:

| Feature | Service(s) | What is sent |
| --- | --- | --- |
| Disc / album identification | MusicBrainz, Discogs | Disc IDs (TOC-derived) and artist/title text queries |
| Rip verification | AccurateRip, CUETools Database | Disc IDs and per-track checksums |
| Cover art | Cover Art Archive, iTunes, Deezer | Release IDs and artist/track text |
| Station discovery | radio-browser.info | Search terms and station requests |
| Internet radio | The server of the station you play, and for iHeart stations also `api.iheart.com` | Station/stream requests and now-playing polling |
| Scrobbling | Last.fm, ListenBrainz | The artist, track, album, and timestamp of what you play |
| Incomplete certificate chains (Linux only) | The certificate authority of a server that leaves out a part of its chain, for example `http://ye1.i.lencr.org/` | A plain web request for that public certificate, nothing about you or the station. None if a proxy is set. On Windows the system itself does this |
| Rich Presence | Discord (local IPC) | Currently-playing artist/track, sent to the Discord client running on your machine |

These services are operated by their respective providers and are governed by **their own privacy policies**, not this one.

## 4. Credentials and Authentication

Scrobbling and other authenticated features require you to provide credentials. RE-MOCT stores them in the configuration file described in Section 2, with the sensitive ones protected at rest:

| Credential | Stored |
| --- | --- |
| Last.fm shared secret, session key, pending auth token | protected |
| ListenBrainz user token | protected |
| Podcast Index secret | protected |
| Last.fm API key, Podcast Index API key | plaintext |
| All usernames | plaintext |

On Windows the protected values are encrypted with DPAPI and bound to your Windows user account, so another account on the same machine cannot read them. On Linux they are scrambled with a machine-keyed XOR, which is **obfuscation, not encryption** - it is described that way deliberately. It defeats a casual read of the file; it will not stop someone who has the file and wants its contents.

A configuration file carried to another machine or another user account will not decode, and RE-MOCT will ask you to authenticate again rather than failing strangely. Treat the file as sensitive on both platforms, and revoke the credentials from the respective service if you believe it has been exposed.

## 5. Your Control

The network features above are optional. If you do not configure scrobbling, do not use internet radio, and do not run metadata lookups or rips, RE-MOCT can be used purely as a local player with no outbound network traffic for those features. Scrobbling and Discord presence in particular only activate once you provide credentials or have Discord running.

## 6. Contact

If you have questions about this policy or the software's behavior, please reach out via the [GitHub repository issues page](https://github.com/RadMageIRL/re-moct/issues).
