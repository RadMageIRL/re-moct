# Phase 0 pure-unit tests - link ONLY the pure units (no WinINet/ncurses/miniaudio),
# so this builds & runs on Linux CI as well as MSYS2/UCRT64.

# The TagLib folder the player links from, for the tests that link TagLib too (PR #95).
if(TAGLIB_LIBRARY_DIRS)
    link_directories(${TAGLIB_LIBRARY_DIRS})
endif()

# Per-platform HTTP transport for tests that link the REAL impl (slice 2): the
# same test drives WinINet on Windows and libcurl on Linux - identical scenarios
# and assertions against both transports, which IS the parity check.
if(WIN32)
    set(HTTP_IMPL ${CMAKE_SOURCE_DIR}/src/platform/win/HttpWinInet.cpp)
    set(HTTP_LIBS wininet)
else()
    set(HTTP_IMPL ${CMAKE_SOURCE_DIR}/src/platform/linux/HttpCurl.cpp)
    set(HTTP_LIBS remoct_curl pthread)
endif()

# Per-platform IPC transport (slice 4) - same idea: one test file drives the
# Windows named pipe AND the Linux Unix-domain socket.
if(WIN32)
    set(IPC_IMPL ${CMAKE_SOURCE_DIR}/src/platform/win/IpcWinPipe.cpp)
else()
    set(IPC_IMPL ${CMAKE_SOURCE_DIR}/src/platform/linux/IpcUnixSocket.cpp)
endif()

# Per-platform CD-I/O transport (slice 6) - cd_toc_test / cd_pipeline_test inject a
# FakeCdIo and link the real impl ONLY to satisfy core::cdio() (never invoked), so
# the same test files run on Windows (WinCdIo IOCTL) AND Linux (SgIoCdIo SG_IO).
# CDIO_LIBS carries the threading dep CDSource.cpp needs when linked on Linux.
if(WIN32)
    set(CDIO_IMPL ${CMAKE_SOURCE_DIR}/src/platform/win/CdIoWin.cpp)
    set(CDIO_LIBS "")
else()
    set(CDIO_IMPL ${CMAKE_SOURCE_DIR}/src/platform/linux/CdIoSgIo.cpp)
    set(CDIO_LIBS pthread)
endif()
# Per-platform plugin-loader transport (Phase 4 slice a) - the same idea as
# HTTP_IMPL/IPC_IMPL: one test file drives the Windows LoadLibrary loader AND the
# Linux dlopen loader through the identical core::loadPlugin policy.
if(WIN32)
    set(PLUGINLOADER_IMPL ${CMAKE_SOURCE_DIR}/src/platform/win/PluginLoaderWin.cpp)
    set(PLUGINLOADER_LIBS "")
else()
    set(PLUGINLOADER_IMPL ${CMAKE_SOURCE_DIR}/src/platform/linux/PluginLoaderPosix.cpp)
    set(PLUGINLOADER_LIBS dl)
endif()

# secret-at-rest backend (DPAPI on Windows / machine-salt obfuscation + MD5 on
# Linux). Config.cpp now calls secret::protect/unprotect, so EVERY test that links
# Config.cpp must also link this backend (the "new dep in a shared TU" rule). The
# Linux impl needs lib/ on the include path for md5.h.
if(WIN32)
    set(SECRET_IMPL ${CMAKE_SOURCE_DIR}/src/platform/win/SecretStoreWin.cpp)
    set(SECRET_LIBS crypt32)
else()
    set(SECRET_IMPL ${CMAKE_SOURCE_DIR}/src/platform/linux/SecretStorePosix.cpp
                    ${CMAKE_SOURCE_DIR}/lib/md5.c)
    set(SECRET_LIBS "")
endif()

add_executable(iheart_sm_test
    iheart_sm_test.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartNowPlayingSM.cpp   # moved in slice c
)
target_include_directories(iheart_sm_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/plugins/stream)
add_test(NAME iheart_sm_test COMMAND iheart_sm_test)

# hls_prime_test: pure prime-to-music-boundary scan (re-pin clip fix, Section A).
# Header-only (HlsPrime.h), so no source to link.
add_executable(hls_prime_test hls_prime_test.cpp)
target_include_directories(hls_prime_test PRIVATE
    ${CMAKE_SOURCE_DIR}/plugins/stream)
add_test(NAME hls_prime_test COMMAND hls_prime_test)

add_executable(ar_crc_test
    ar_crc_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ar_crc.cpp
)
target_include_directories(ar_crc_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME ar_crc_test COMMAND ar_crc_test)

# core::INotify seam (slice 7) - pure FakeNotify-backed content test (no PowerShell,
# no process spawn, Linux-CI safe). Header-only consumer adapter (Toast.h), so no
# extra TUs; the transport (NotifyWinToast.cpp) is proven at the live toast gate.
add_executable(notify_toast_test notify_toast_test.cpp)
target_include_directories(notify_toast_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME notify_toast_test COMMAND notify_toast_test)

# notify-send argv builder (slice 5) - Linux-only, as the CD tests are Windows-
# only. Proves the injection-safety surface headless: buildNotifyArgv() puts
# title/body in argv slots verbatim (no shell) with a leading "--" so a
# dash-leading title can't be read as an option. The argv (NotifyArgv.h) lives
# under src/platform/linux/ - transport knowledge, not in the core headers.
if(UNIX)
    add_executable(notify_argv_test notify_argv_test.cpp)
    target_include_directories(notify_argv_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src/platform/linux)
    add_test(NAME notify_argv_test COMMAND notify_argv_test)
endif()

# SG_IO CD-seam CDB builders (slice 6) - Linux-only, as the CD-IO transport is.
# Asserts the EXACT SCSI CDB bytes (CdbSgIo.h) headless: READ CD 0xBE byte-9
# 0x10/0x12 (the C2 request the non-C2 gate drive can't run live), LBA/transfer
# big-endian, READ TOC 0x43 MSF/format, SET CD SPEED 0xBB, INQUIRY, TUR. The
# CDBs live under src/platform/linux/ (transport knowledge), like NotifyArgv.h.
if(UNIX)
    add_executable(cdb_sgio_test cdb_sgio_test.cpp)
    target_include_directories(cdb_sgio_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src/platform/linux)
    add_test(NAME cdb_sgio_test COMMAND cdb_sgio_test)
endif()

# core::IHttp seam - pure FakeHttp-backed parse test (no WinINet, Linux-CI safe).
add_executable(http_seam_test http_seam_test.cpp)
target_include_directories(http_seam_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
add_test(NAME http_seam_test COMMAND http_seam_test)

# Vendored MD5 (slice 2) - RFC 1321 reference vectors + padding-boundary lengths
# + a raw-UTF-8 api_sig-shaped vector, against lib/md5.c (the one signing code
# path behind LastFm's api_sig on BOTH platforms). Pure, both matrix jobs.
add_executable(md5_test
    md5_test.cpp
    ${CMAKE_SOURCE_DIR}/lib/md5.c
)
target_include_directories(md5_test PRIVATE ${CMAKE_SOURCE_DIR}/lib)
add_test(NAME md5_test COMMAND md5_test)

# secret-at-rest: base64 codec (round-trip + defensive decode) + secret protect/
# unprotect through the REAL platform backend - DPAPI on Windows (needs crypt32),
# machine-salt obfuscation + MD5 on Linux. Same test file, both matrix jobs.
add_executable(secret_store_test secret_store_test.cpp ${SECRET_IMPL})
target_include_directories(secret_store_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(secret_store_test PRIVATE ${SECRET_LIBS})
add_test(NAME secret_store_test COMMAND secret_store_test)

# podcast-parser (Podcasts slice 1) - include/PodcastFeed.h proven in ISOLATION
# before any [Podcasts] UI/HTTP wiring: the one genuinely-new, genuinely-messy
# routine (RSS/Atom XML-in-the-wild) validated standalone. Header-only, so no
# source to link. Inline rule cases + three real feed fixtures (ART19 + acast)
# found via PODCAST_FIXTURE_DIR. Pure, both matrix jobs.
add_executable(podcast_parse_test podcast_parse_test.cpp)
target_include_directories(podcast_parse_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(podcast_parse_test PRIVATE
    PODCAST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/podcasts")
add_test(NAME podcast_parse_test COMMAND podcast_parse_test)

# podcast-chapters (Podcasts v1.4.0) - parsePodcastChaptersJson (PodcastChapters.h)
# proven in ISOLATION, the single trust boundary for a feed-published chapters
# document off the open internet and re-read from a disk sidecar. Header-only, so no
# source to link; needs lib/ for the vendored json.hpp. The full hostile-input
# matrix - garbage, wrong shapes, out-of-range values, oversized/control-char
# titles, disorder, dupes, and volume caps. Pure, device-free, both matrix jobs.
add_executable(podcast_chapters_test podcast_chapters_test.cpp)
target_include_directories(podcast_chapters_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
add_test(NAME podcast_chapters_test COMMAND podcast_chapters_test)

# library-index (Library slice 1) - LibraryIndex.h proven in ISOLATION before any
# caller exists: the record model, the on-disk FORMAT, and the hierarchy queries
# the [Library] pane will consume. Header-only with NO dependency beyond the
# standard library, so there is nothing to link and no lib/ include - the scanner
# (TagLib, directory walk) is slice 2 and deliberately absent here. The format's
# first field is a path, i.e. identity, so the central assertion is EXACT
# round-trip through tabs, newlines, backslashes, NULs and non-ASCII; the config
# file's lossy tab-fold would have produced an index that parses clean and
# resolves to nothing. Includes a MEASURED scale pass (real 2773, synthetic
# 100k), printed rather than asserted as a promised number. Device-free, both
# matrix jobs.
# browser-pins - the browser's pinned-row order, asserted rather than read. The
# order used to live in two hand-maintained lists (refreshDir's pushes and the
# sort comparator) that had to agree; [Library] was added to one and not the
# other, sorted as an ordinary file, and rendered at the bottom of the pane -
# a hardware-gate failure whose insert had been correct all along. One list now,
# and this is what keeps it one: the exact rendered sequence, the strict-weak-
# ordering contract the old chain violated, and a full sort reproducing it.
# Header-only, pure, both matrix jobs.
add_executable(browser_pins_test browser_pins_test.cpp)
target_include_directories(browser_pins_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME browser_pins_test COMMAND browser_pins_test)

# browser-sections (slice 17) - the virtual-section flag SET, which four separate
# hand-written copies used to disagree about. The poll's copy tested one flag of
# ten and so ran refreshDir() from inside a live section. Header-only, pure, both
# matrix jobs - the same shape and the same reason as browser_pins_test above.
add_executable(browser_sections_test browser_sections_test.cpp)
target_include_directories(browser_sections_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME browser_sections_test COMMAND browser_sections_test)

# rip-selection (CD-S1) - which tracks to rip, and which track each one IS on
# the disc. is_first/is_last choose the AccurateRip CRC skip window, so deriving
# them from loop position instead of TOC position produces a WRONG checksum
# rather than a failed lookup. Pure, header-only, both matrix jobs.
add_executable(rip_selection_test rip_selection_test.cpp)
target_include_directories(rip_selection_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME rip_selection_test COMMAND rip_selection_test)

# htoa-span - is there a hidden track ahead of track 1, and how far does it run.
#
# Detection is TOC-only, so the whole question is arithmetic over track 1's read
# address and needs no drive. The forbidden change is that Relish - track 1 at
# LBA 32, the CD-path regression disc - must never qualify: if it ever does,
# "a disc without HTOA behaves exactly as it did" stops being provable. Pure,
# header-only, both matrix jobs.
add_executable(htoa_span_test htoa_span_test.cpp)
target_include_directories(htoa_span_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME htoa_span_test COMMAND htoa_span_test)

# cd-track-select (CD slice 3) - which marked playlist row means which TOC track.
#
# A track's NUMBER is not its TOC INDEX. They coincide on an ordinary audio CD, so
# `num - 1` passes every test written against one and then selects the wrong track
# on a disc with a data track or non-contiguous numbering. Same class as CD-S1's
# finding (5). The drop count is asserted too: it is the slot a future HTOA row
# lands in, and a silent drop there would throw away something a user marked.
# Pure, header-only, both matrix jobs.
add_executable(cd_track_select_test cd_track_select_test.cpp)
target_include_directories(cd_track_select_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME cd_track_select_test COMMAND cd_track_select_test)

# ar-status-label (CD slice 4) - every AccurateRip status has its own words.
#
# Seven readers consume ARStatus and the wrong ones were wrong for one shared
# reason: a fall-through absorbed a value nobody listed, so "never asked" printed
# as "no match" and, in CUETools mode, stamped ACCURATERIP=AR: network error into
# the user's files permanently. Asserts every status maps to its own non-empty
# label and none lands on the sentinel, so deleting a case fails the test.
# Pure, header-only, both matrix jobs.
add_executable(ar_status_label_test ar_status_label_test.cpp)
target_include_directories(ar_status_label_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME ar_status_label_test COMMAND ar_status_label_test)

# pane-scroll (Library slice 9) - the cursor/scroll rule BOTH list panes share.
#
# Same reason browser_pins_test exists: the rule used to live in two places free to
# disagree. The playlist reconciled at draw time; the browser had a partial copy
# called from four handlers and never from the draw, so a repopulate, a delete, a
# resize or a by-name cursor restore each left the cursor off-pane. The central
# assertions are the reported bug as a single case, and that the landing policy is
# MINIMAL movement - a visible cursor must not move the view at all.
# Header-only, links nothing, both matrix jobs.
add_executable(pane_scroll_test pane_scroll_test.cpp)
target_include_directories(pane_scroll_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME pane_scroll_test COMMAND pane_scroll_test)

add_executable(library_index_test library_index_test.cpp)
target_include_directories(library_index_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include)
add_test(NAME library_index_test COMMAND library_index_test)

# library-level (Library slice 4) - the [Library] level state machine: three levels
# times two directions, the three remembered cursors, and the level-3 row label.
# Header-only, links nothing, both matrix jobs.
#
# It exists because the alternative is a state machine written inside a curses key
# handler, where the off-by-one that lives in six transitions is reachable only by
# pressing keys. The central assertions are the staleness rule - no index from
# libidx::tracksForAlbum may escape as a stored identity - and that descending into
# a DIFFERENT album does not restore the previous album's track cursor.
add_executable(library_level_test library_level_test.cpp)
target_include_directories(library_level_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include)
add_test(NAME library_level_test COMMAND library_level_test)

# library-scanner (Library slice 2) - the walk, the TagLib read, the incremental
# revalidation and the atomic index write, exercised against a REAL temporary
# directory tree (a scanner not run against a real filesystem is not tested).
# Links PlaylistManager.cpp as well, because the audio-extension list moved into
# the shared AudioExts.h and both readers have to be proven to agree - that is
# the playlist-add check, and it is only possible now the list is liftable.
# The central case is the cancellation invariant: a cancelled scan is marked
# incomplete AND leaves the index file byte-identical, because deletion-on-unseen
# would otherwise mass-delete records for files the walk never reached. The
# real-collection pass is opt-in via REMOCT_LIBRARY_SCAN_ROOT so a CI runner with
# no music stays green. Both matrix jobs.
# playlist-encoding - a legacy CP1252 .m3u/.pls/.xspf must LOAD, not crash. On
# Windows std::filesystem decodes a narrow path as UTF-8 and throws on anything
# else, from fs::path AND from fs::exists(p, ec), so one ordinary legacy playlist
# used to terminate the application (nothing in UIManager catches). Pins both
# halves: the loaders no longer throw, and the named track actually loads because
# the line is rescued to UTF-8 rather than skipped. Both matrix jobs.
add_executable(playlist_encoding_test
    playlist_encoding_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
)
target_include_directories(playlist_encoding_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${TAGLIB_INCLUDE_DIRS} ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${WAVPACK_INCLUDE})
target_link_libraries(playlist_encoding_test PRIVATE ${TAGLIB_LIBRARIES})
add_test(NAME playlist_encoding_test COMMAND playlist_encoding_test)

# playlists_test: several playlists that stay. The files, the exchange of the rows when
# another list plays, damaged files, files of a later version, a folder that can not be
# written to, and a program that is ended by force while it writes. Both matrix jobs.
add_executable(playlists_test
    playlists_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Playlists.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistStore.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(playlists_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${TAGLIB_INCLUDE_DIRS})
find_package(Threads REQUIRED)
target_link_libraries(playlists_test PRIVATE ${TAGLIB_LIBRARIES} Threads::Threads)
add_test(NAME playlists_test COMMAND playlists_test)
set_tests_properties(playlists_test PROPERTIES TIMEOUT 180)

add_executable(library_scanner_test
    library_scanner_test.cpp
    ${CMAKE_SOURCE_DIR}/src/LibraryScanner.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
)
target_include_directories(library_scanner_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${TAGLIB_INCLUDE_DIRS} ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${WAVPACK_INCLUDE})
target_link_libraries(library_scanner_test PRIVATE ${TAGLIB_LIBRARIES})
add_test(NAME library_scanner_test COMMAND library_scanner_test)
set_tests_properties(library_scanner_test PROPERTIES TIMEOUT 300)

# podcast-client (Podcasts slice 2) - the fetch-and-parse glue over the core::IHttp
# seam, proven headless with a FakeHttp (core::setHttp). Asserts the feed-sized
# request (64 MB cap / 30 s) and the fetched-vs-parsed distinction the honest
# toasts use. Links the real HTTP impl only to define http()/setHttp() (the fake
# overrides at runtime), exactly like scrobble_request_test. Both matrix jobs.
add_executable(podcast_client_test
    podcast_client_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PodcastClient.cpp
    ${HTTP_IMPL}
)
target_include_directories(podcast_client_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(podcast_client_test PRIVATE ${HTTP_LIBS})
add_test(NAME podcast_client_test COMMAND podcast_client_test)

# podcast-index (Podcasts slice 6) - the byterm search client's PURE pieces:
# authToken (reused MBLookup SHA-1 -> lowercase hex) and parse (feeds[] extraction +
# defensive floor). No live network here; links the real HTTP impl only so http() is
# defined (search() is not called), same as podcast_client_test. Both matrix jobs.
add_executable(podcastindex_parse_test
    podcastindex_parse_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PodcastIndex.cpp
    ${CMAKE_SOURCE_DIR}/src/MBLookup.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${HTTP_IMPL}
)
target_include_directories(podcastindex_parse_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_compile_definitions(podcastindex_parse_test PRIVATE
    PODCASTINDEX_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/podcastindex")
target_link_libraries(podcastindex_parse_test PRIVATE ${HTTP_LIBS})
add_test(NAME podcastindex_parse_test COMMAND podcastindex_parse_test)

# podcast-state (Podcasts slice 3) - the episode identity resolver (PodcastFeed.h)
# + the DigiConfig podcast_progress round-trip (resume pos + played flag). Links
# Config.cpp (+ the secret backend it now depends on), redirects the config dir to a
# temp. Pure, both matrix jobs.
# config-stats (Library slice 13) - play-count key normalisation and the migration
# that repairs configs written before it. The ONLY slice in the campaign that rewrites
# persisted user data, so this asserts the things a rollback would otherwise have to:
# no count is lost (sum in == sum out), nothing is dropped, the merge is idempotent,
# the platform split holds, and THE BACKUP IS NEVER CLOBBERED.
#
# Links Config.cpp + the secret backend, same as podcast_state_test. Config.cpp gained
# an include of LibraryIndex.h in this slice; that header is pure and library-free, so
# it adds no link dependency - which this target existing and building proves.
add_executable(config_stats_test
    config_stats_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Config.cpp
    ${SECRET_IMPL}   # Config.cpp -> secret::protect/unprotect
)
target_include_directories(config_stats_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(config_stats_test PRIVATE ${SECRET_LIBS})
add_test(NAME config_stats_test COMMAND config_stats_test)

# One settings file, several processes (experimental-detachengine, F2c).
add_executable(settings_merge_test
    settings_merge_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Config.cpp
    ${SECRET_IMPL}
)
target_include_directories(settings_merge_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(settings_merge_test PRIVATE ${SECRET_LIBS})
add_test(NAME settings_merge_test COMMAND settings_merge_test)

# cd_config_test: cd_preserve_playlist (on when the key is missing, also in a file of an
# older version) and the CD tracks of the playlist, through a save and a load.
add_executable(cd_config_test
    cd_config_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Config.cpp
    ${SECRET_IMPL}
)
target_include_directories(cd_config_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(cd_config_test PRIVATE ${SECRET_LIBS})
add_test(NAME cd_config_test COMMAND cd_config_test)
# The patch on lib/miniaudio.h for a sound device that can not be opened again. Its own
# copy of miniaudio, with WASAPI: the other tests have the silent backend only.
if(WIN32)
    add_executable(wasapi_reroute_test wasapi_reroute_test.cpp)
    target_include_directories(wasapi_reroute_test PRIVATE ${CMAKE_SOURCE_DIR}/lib)
    add_test(NAME wasapi_reroute_test COMMAND wasapi_reroute_test)
    set_tests_properties(wasapi_reroute_test PROPERTIES TIMEOUT 60)
endif()

add_executable(play_count_test play_count_test.cpp)
target_include_directories(play_count_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME play_count_test COMMAND play_count_test)

if(UNIX)
    find_package(Threads REQUIRED)
    add_executable(linux_session_test linux_session_test.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/linux/NotifyNotifySend.cpp)
    target_include_directories(linux_session_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src/platform/linux)
    target_link_libraries(linux_session_test PRIVATE Threads::Threads)
    add_test(NAME linux_session_test COMMAND linux_session_test)
    set_tests_properties(linux_session_test PROPERTIES TIMEOUT 60)
endif()

add_executable(podcast_state_test
    podcast_state_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Config.cpp
    ${SECRET_IMPL}   # Config.cpp -> secret::protect/unprotect
)
target_include_directories(podcast_state_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(podcast_state_test PRIVATE ${SECRET_LIBS})
add_test(NAME podcast_state_test COMMAND podcast_state_test)

# Queue-aware preload (XF C3) - resolveNextPath (NextArm.h) precedence table
# against the REAL PlaylistManager: repeat-one beats all, queue head beats
# peekNext, FIFO head-only, CD/stream rejected, shuffle + repeat-all wrap.
# Device-free (only the resolver is instantiated; reconcileNextArm never called
# here so no AudioManager linkage) - both matrix jobs. The reconcile/arming half
# is xfade_handoff_test's P4 block (needs a device). NextArm.h pulls in
# AudioManager.h for the reconcile decl, hence the lib/ + taglib include dirs.
add_executable(next_resolver_test
    next_resolver_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
)
# Playlist membership (library slice 15). PlaylistManager::indexOfPath is the one
# answer to "is this file already in the playlist": case- and separator-folded on
# Windows, the identity on Linux, and NEVER extension-folded. Same link set as
# next_resolver_test - device-free, filesystem-free, both matrix jobs. No new
# library on the line: foldPathKey lives in LibraryIndex.h, which is pure and
# std-only, so this is an include and not a dependency.
add_executable(playlist_dedup_test
    playlist_dedup_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
)
target_include_directories(playlist_dedup_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${TAGLIB_INCLUDE_DIRS} ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${WAVPACK_INCLUDE})
target_link_libraries(playlist_dedup_test PRIVATE ${TAGLIB_LIBRARIES})
add_test(NAME playlist_dedup_test COMMAND playlist_dedup_test)
target_include_directories(next_resolver_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${TAGLIB_INCLUDE_DIRS} ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${WAVPACK_INCLUDE})
target_link_libraries(next_resolver_test PRIVATE ${TAGLIB_LIBRARIES})
add_test(NAME next_resolver_test COMMAND next_resolver_test)

# Viz FFT (Slice C) - include/VizFFT.h proven in ISOLATION before it touched
# computeVizBins(): DC / bin-centred sines / 100 Hz-20 kHz sweep alias check
# (the old stride-4 DFT folds above ~sr/8) / Parseval / frame-cost gate vs the
# old per-band strided DFT. Pure, both matrix jobs.
add_executable(viz_fft_test viz_fft_test.cpp)
target_include_directories(viz_fft_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME viz_fft_test COMMAND viz_fft_test)

# core::IHttp POST seam (group b) - end-to-end request test. Links the real
# LastFm/ListenBrainz consumers + the REAL platform transport (satisfies
# core::http(); the test injects a FakeHttp via setHttp to assert the request
# each consumer builds: verb, content-type, auth header, UTF-8 body). Portable
# since slice 2 (both matrix jobs).
add_executable(scrobble_request_test
    scrobble_request_test.cpp
    ${CMAKE_SOURCE_DIR}/src/LastFm.cpp
    ${CMAKE_SOURCE_DIR}/src/ListenBrainz.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${HTTP_IMPL}
    ${CMAKE_SOURCE_DIR}/lib/md5.c
)
target_include_directories(scrobble_request_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(scrobble_request_test PRIVATE ${HTTP_LIBS})
add_test(NAME scrobble_request_test COMMAND scrobble_request_test)

# group (c) - CoverArt request test. Links CoverArt (portable) + the real
# transport; injects a FakeHttp to assert per-call UA, reject_truncated, and the
# FollowSameScheme redirect policy. CDRipper AR/CTDB are covered by the pure
# urlIsSecureScheme test + the Joan Osborne rip gate (that TU is too heavy to
# link). Portable since slice 2.
add_executable(group_c_request_test
    group_c_request_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CoverArt.cpp
    ${HTTP_IMPL}
)
target_include_directories(group_c_request_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(group_c_request_test PRIVATE ${HTTP_LIBS})
add_test(NAME group_c_request_test COMMAND group_c_request_test)

# slice 4 - REAL-socket test of the cancel + session capabilities (localhost
# fixture; a fake cannot prove these): prompt mid-body cancel (the "stop
# mid-segment must not hang 8s" gate), keep-alive connection reuse across one
# session (on Linux this is the live proof of the CURLSH share-handle pool),
# and pre-cancelled fetch never touching the network. Portable since slice 2 -
# one file, a platform shim, both transports.
add_executable(http_cancel_test
    http_cancel_test.cpp
    ${HTTP_IMPL}
)
target_include_directories(http_cancel_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(http_cancel_test PRIVATE ${HTTP_LIBS}
    $<$<PLATFORM_ID:Windows>:ws2_32>)
add_test(NAME http_cancel_test COMMAND http_cancel_test)
# Every wait in the fixture is bounded (~2s socket caps, 300ms cancel) - a run
# anywhere near this limit is a hang (the accept()-unblock class), not
# slowness. Fail fast in CI instead of eating ctest's 25-min default.
set_tests_properties(http_cancel_test PROPERTIES TIMEOUT 60)

# slice 4 - IHeart metadata request test. Links the REAL IHeartRadio consumer +
# the real transport and injects a FakeHttp to assert the session config (UA,
# 5s timeout) + per-request shape (Accept header, pragma, 4MB cap, no cancel
# token) and the three verified endpoints. Portable since slice 2.
add_executable(iheart_request_test
    iheart_request_test.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartRadio.cpp   # moved in slice c
    ${HTTP_IMPL}
)
target_include_directories(iheart_request_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream)
target_link_libraries(iheart_request_test PRIVATE ${HTTP_LIBS})
add_test(NAME iheart_request_test COMMAND iheart_request_test)

# hls_pipeline_test: FakeHttp (core::setHttp) through the REAL StreamSource
# HLS/AAC pipeline - open -> hlsConnect -> producerWorkerAAC -> segment pump ->
# FDK decode -> ring -> readFrames. The Phase-0 Tier-2 replay idea realized on
# the slice-4 seam: synthetic manifests + real FDK-encoded ADTS. Prebuffer,
# underrun->rebuffer self-heal, timed-ID3 now-playing, and the prompt-close
# cancel gate (headless twin of the "mid-segment stop <1s" 7of9 gate). The
# ICY/continuous path (raw WinINet by design, Linux twin = slice 3) stays
# live-gate-only. Portable since slice 2 - the HLS pump runs on both platforms.
add_executable(hls_pipeline_test
    hls_pipeline_test.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/StreamSource.cpp        # moved in slice c
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartRadio.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartIdentity.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartNowPlayingSM.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartDeepLog.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${HTTP_IMPL}
)
target_include_directories(hls_pipeline_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream ${FDKAAC_INCLUDE} ${STREAM_CODEC_INCLUDES})
target_link_libraries(hls_pipeline_test PRIVATE ${FDKAAC_LIB} ${STREAM_CODEC_LIBS} ${HTTP_LIBS}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:m>)
add_test(NAME hls_pipeline_test COMMAND hls_pipeline_test)
set_tests_properties(hls_pipeline_test PROPERTIES TIMEOUT 120)

# hls_id3_label_test: several ID3 tags in front of a segment, through the same real
# pipeline. Plain HLS shows the song they name; an iHeart label is left to its
# state machine. The second half runs in real time, hence the longer limit.
add_executable(hls_id3_label_test
    hls_id3_label_test.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/StreamSource.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartRadio.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartIdentity.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartNowPlayingSM.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartDeepLog.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${HTTP_IMPL}
)
target_include_directories(hls_id3_label_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream ${FDKAAC_INCLUDE} ${STREAM_CODEC_INCLUDES})
target_link_libraries(hls_id3_label_test PRIVATE ${FDKAAC_LIB} ${STREAM_CODEC_LIBS} ${HTTP_LIBS}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:m>)
add_test(NAME hls_id3_label_test COMMAND hls_id3_label_test)
set_tests_properties(hls_id3_label_test PROPERTIES TIMEOUT 180)

# The rules behind it (which tag names the song, when a label may change), and the
# station cache shared with SniffIHeartRadio. Both are header-only.
add_executable(id3_nowplaying_test id3_nowplaying_test.cpp)
target_include_directories(id3_nowplaying_test PRIVATE ${CMAKE_SOURCE_DIR}/plugins/stream)
add_test(NAME id3_nowplaying_test COMMAND id3_nowplaying_test)
set_tests_properties(id3_nowplaying_test PROPERTIES TIMEOUT 60)
add_executable(station_cache_test station_cache_test.cpp)
target_include_directories(station_cache_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream)
target_link_libraries(station_cache_test PRIVATE $<$<PLATFORM_ID:Linux>:pthread>)
add_test(NAME station_cache_test COMMAND station_cache_test)
set_tests_properties(station_cache_test PROPERTIES TIMEOUT 120)

# icy_pipeline_test (slice 3): a REAL localhost ICY server fixture through the
# REAL StreamSource Continuous path - connect (raw WinINet / curl twin) ->
# readAudio de-interleave -> FDK -> ring -> readFrames. Closes the slice-0
# "ICY is live-gate-only" limit; run green on the Windows baseline BEFORE the
# Linux twin landed (baseline-first). Covers: Icy-MetaData request, metaint
# alignment across two title transitions (the offset-0 invariant), server-drop
# reconnect self-heal, bounded close on a silent stream, no-metaint passthrough.
add_executable(icy_pipeline_test
    icy_pipeline_test.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/StreamSource.cpp        # moved in slice c
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartRadio.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartIdentity.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartNowPlayingSM.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartDeepLog.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${HTTP_IMPL}
)
target_include_directories(icy_pipeline_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream ${FDKAAC_INCLUDE} ${STREAM_CODEC_INCLUDES})
target_link_libraries(icy_pipeline_test PRIVATE ${FDKAAC_LIB} ${STREAM_CODEC_LIBS} ${HTTP_LIBS}
    $<$<PLATFORM_ID:Windows>:ws2_32>
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:m>)
add_test(NAME icy_pipeline_test COMMAND icy_pipeline_test)
set_tests_properties(icy_pipeline_test PROPERTIES TIMEOUT 180)

# slice 6 - Discord IPC seam test. Links the REAL DiscordRP consumer + the
# platform impl TU (linked only to satisfy core::ipc(); never invoked - the
# test injects a FakeIpc via constructor injection) and asserts the protocol
# frames the consumer builds: handshake shape, endpoint probe order,
# SET_ACTIVITY framing + jsonEscape, activity-null clear, CLOSE rejection, and
# lazy reconnect after channel death. Windows-only until slice 4 delivered the
# Unix-socket impl; portable since - pure protocol, both matrix jobs.
add_executable(discord_ipc_test
    discord_ipc_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiscordRP.cpp
    ${IPC_IMPL}
)
target_include_directories(discord_ipc_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
add_test(NAME discord_ipc_test COMMAND discord_ipc_test)

# The media card and Discord as the engine's (experimental-detachengine, F4),
# with imitations of the card, the pipe and every search. The test defines the
# real ones itself, as functions that must not be reached.
add_executable(integrations_test
    integrations_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Integrations.cpp
    ${CMAKE_SOURCE_DIR}/src/DiscordRP.cpp
)
target_include_directories(integrations_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
if(NOT WIN32)
    target_link_libraries(integrations_test PRIVATE pthread)
endif()
add_test(NAME integrations_test COMMAND integrations_test)

# slice 4 - REAL-transport IPC test (the fixture twin of http_cancel_test): a
# real local server (Windows: CreateNamedPipe; Linux: Unix-socket listener in a
# sandboxed XDG_RUNTIME_DIR) through the REAL impl via core::ipc(). Proves the
# three primitives' semantics per platform: whole-buffer send, waitReadable
# min_bytes/timeout/broken-peer behavior, recvSome byte accounting + EOF, the
# dead-peer send (Linux: the MSG_NOSIGNAL regression case - a miss here is a
# SIGPIPE death, not an assert), and (Linux) the flatpak/snap/env discovery
# order. Run green on the untouched Windows baseline FIRST (slice-3 pattern).
add_executable(ipc_echo_test
    ipc_echo_test.cpp
    ${IPC_IMPL}
)
target_include_directories(ipc_echo_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(ipc_echo_test PRIVATE
    $<$<PLATFORM_ID:Linux>:pthread>)
add_test(NAME ipc_echo_test COMMAND ipc_echo_test)
# Every wait is bounded (2s waits, 300ms timeouts) - a run near this limit is a
# hang (a blocked ConnectNamedPipe/accept), not slowness. Fail fast in CI.
set_tests_properties(ipc_echo_test PROPERTIES TIMEOUT 60)

# slice 8 CD-I/O seam test - made portable at slice 6 (CDIO_IMPL). FakeCdIo via
# ctor injection through the REAL CDSource; the impl TU is linked only to satisfy
# core::cdio() (never invoked). Asserts the TOC parse against canned discs:
# Relish-shaped non-standard pregap (T1 @ LBA 182), Enhanced-CD data track +
# second-session leadout, malformed-TOC guards, drive-model → AR offset lookup,
# media checks. The rip path's readRaw shape is proven by the Joan Osborne gate
# (CDRipper's TU is too heavy to link). Runs on Windows AND Linux now.
add_executable(cd_toc_test
    cd_toc_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CDIO_IMPL}
)
target_include_directories(cd_toc_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(cd_toc_test PRIVATE ${CDIO_LIBS})
add_test(NAME cd_toc_test COMMAND cd_toc_test)

# ── Slice 0 (Phase 2 prep) - the thin replay net ──────────────────────────────
# cd_pipeline_test: FakeCdIo through the REAL CDSource playback pipeline -
# playTrack -> readerWorker -> SPSC ring -> readFrames. Byte-exact PCM fidelity
# across the thread boundary, seek flush, pause continuity, backpressure,
# silence-fill on transient errors, media-removal hard stop, teardown states.
# Portable at slice 6 (timing via PortUtil: port::tickMs/port::sleepMs).
add_executable(cd_pipeline_test
    cd_pipeline_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CDIO_IMPL}
)
target_include_directories(cd_pipeline_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(cd_pipeline_test PRIVATE ${CDIO_LIBS})
add_test(NAME cd_pipeline_test COMMAND cd_pipeline_test)
set_tests_properties(cd_pipeline_test PROPERTIES TIMEOUT 120)

# input_wait_test: a key or a word from another thread ends the wait of the UI loop at once
# (include/InputWait.h). Header only; both jobs.
add_executable(input_wait_test input_wait_test.cpp)
target_include_directories(input_wait_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(input_wait_test PRIVATE $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Windows>:user32>)
add_test(NAME input_wait_test COMMAND input_wait_test)
set_tests_properties(input_wait_test PROPERTIES TIMEOUT 120)

if(WIN32)
    # xfade_handoff_test: the REAL AudioManager on generated WAVs through a real
    # (muted) device - the swap-adjacent file path Slice B restructures: gapless
    # EOF swap + track_swap_flag_ install, crossfade trigger/mix/completion,
    # clearNext mid-crossfade (teardownNext), end-without-preload.
    # Needs an audio device: SKIPs (exit 77) when none can be opened.
    # Slice c: AudioManager drives the stream through a LOADED plugin now, so it no
    # longer references any streaming-source symbol - this file crossfade test drops
    # the moved StreamSource/IHeart* stack and instead links the loader (PluginHost +
    # PluginLoaderWin). No .so sits beside the test binary, so loadPlugin returns null
    # and streaming is disabled (graceful) - irrelevant to the file crossfade path.
    add_executable(xfade_handoff_test
        xfade_handoff_test.cpp
        ${CMAKE_SOURCE_DIR}/src/AudioManager.cpp
        # P3 product-path block: the real PlaylistManager drives the repeat/queue
        # decisions exactly as main.cpp's callbacks do (TagLib already linked).
        ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
        # stream-record R1: AudioManager owns the capture engine (the tap's
        # teardown ordering lives inside AudioManager), so this target carries
        # the recorder + its two encoders. Inert here - nothing arms it.
        ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
        ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/PluginLoaderWin.cpp
        ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
        ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
        ${CMAKE_SOURCE_DIR}/src/Log.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/HttpWinInet.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/CdIoWin.cpp
    )
    target_include_directories(xfade_handoff_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
        ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
        ${TAGLIB_INCLUDE_DIRS})
    target_compile_definitions(xfade_handoff_test PRIVATE UNICODE _UNICODE)
    target_include_directories(xfade_handoff_test PRIVATE
        ${LAME_INCLUDE} ${EBUR128_INCLUDE})   # stream-record R1: recorder deps
    target_link_libraries(xfade_handoff_test PRIVATE
        ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
        ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB}
        ${LAME_LIB} ${EBUR128_LIB}            # stream-record R1: recorder deps
        ${WAVPACK_LIB} wininet winmm ole32)
    add_test(NAME xfade_handoff_test COMMAND xfade_handoff_test)
    set_tests_properties(xfade_handoff_test PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)

    # cd_advance_test: one CD track after the other through the REAL AudioManager with
    # an imitation of a drive (the test defines core::cdio() itself). Every track is
    # heard to its end and none is skipped. Always the silent backend, in every build.
    add_executable(cd_advance_test
        cd_advance_test.cpp
        ${CMAKE_SOURCE_DIR}/src/AudioManager.cpp
        ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
        ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/PluginLoaderWin.cpp
        ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
        ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
        ${CMAKE_SOURCE_DIR}/src/Log.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/HttpWinInet.cpp
    )
    target_include_directories(cd_advance_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
        ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
        ${TAGLIB_INCLUDE_DIRS})
    target_compile_definitions(cd_advance_test PRIVATE UNICODE _UNICODE
        MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL)
    target_include_directories(cd_advance_test PRIVATE
        ${LAME_INCLUDE} ${EBUR128_INCLUDE})
    target_link_libraries(cd_advance_test PRIVATE
        ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
        ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB}
        ${LAME_LIB} ${EBUR128_LIB}
        ${WAVPACK_LIB} wininet winmm ole32)
    add_test(NAME cd_advance_test COMMAND cd_advance_test)
    set_tests_properties(cd_advance_test PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
    # engine_clock_test (experimental-detachengine, B2a): the REAL AudioManager,
    # PlaylistManager and Engine on a real (muted) device and no UI: a playlist
    # plays through on the engine's own clock alone, and the engine lock keeps
    # the clock out while another thread holds it. SKIPs without a device.
    add_executable(engine_clock_test
        engine_clock_test.cpp
        ${CMAKE_SOURCE_DIR}/src/Engine.cpp
        ${CMAKE_SOURCE_DIR}/src/Playlists.cpp
        ${CMAKE_SOURCE_DIR}/src/PlaylistStore.cpp
        ${CMAKE_SOURCE_DIR}/src/CdDeck.cpp
        ${CMAKE_SOURCE_DIR}/src/PlaybackServices.cpp
        ${CMAKE_SOURCE_DIR}/src/AudioManager.cpp
        # P3 product-path block: the real PlaylistManager drives the repeat/queue
        # decisions exactly as main.cpp's callbacks do (TagLib already linked).
        ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
        # stream-record R1: AudioManager owns the capture engine (the tap's
        # teardown ordering lives inside AudioManager), so this target carries
        # the recorder + its two encoders. Inert here - nothing arms it.
        ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
        ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/PluginLoaderWin.cpp
        ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
        ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
        ${CMAKE_SOURCE_DIR}/src/Log.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/HttpWinInet.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/CdIoWin.cpp
    )
    target_include_directories(engine_clock_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
        ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
        ${TAGLIB_INCLUDE_DIRS})
    target_compile_definitions(engine_clock_test PRIVATE UNICODE _UNICODE)
    target_include_directories(engine_clock_test PRIVATE
        ${LAME_INCLUDE} ${EBUR128_INCLUDE})   # stream-record R1: recorder deps
    target_link_libraries(engine_clock_test PRIVATE
        ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
        ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB}
        ${LAME_LIB} ${EBUR128_LIB}            # stream-record R1: recorder deps
        ${WAVPACK_LIB} wininet winmm ole32)
    add_test(NAME engine_clock_test COMMAND engine_clock_test)
    set_tests_properties(engine_clock_test PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    # engine_server_test (experimental-detachengine, B3): the same engine, reached by
    # clients over the system's local endpoint in the format of EngineWire.h.
    add_executable(engine_server_test
        engine_server_test.cpp
        ${CMAKE_SOURCE_DIR}/src/Engine.cpp
        ${CMAKE_SOURCE_DIR}/src/Playlists.cpp
        ${CMAKE_SOURCE_DIR}/src/PlaylistStore.cpp
        ${CMAKE_SOURCE_DIR}/src/CdDeck.cpp
        ${CMAKE_SOURCE_DIR}/src/PlaybackServices.cpp
        ${CMAKE_SOURCE_DIR}/src/EngineServer.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/LocalEndpointWin.cpp
        ${CMAKE_SOURCE_DIR}/src/AudioManager.cpp
        # P3 product-path block: the real PlaylistManager drives the repeat/queue
        # decisions exactly as main.cpp's callbacks do (TagLib already linked).
        ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
        # stream-record R1: AudioManager owns the capture engine (the tap's
        # teardown ordering lives inside AudioManager), so this target carries
        # the recorder + its two encoders. Inert here - nothing arms it.
        ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
        ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
        ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/PluginLoaderWin.cpp
        ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
        ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
        ${CMAKE_SOURCE_DIR}/src/Log.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/HttpWinInet.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/CdIoWin.cpp
    )
    target_include_directories(engine_server_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
        ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
        ${TAGLIB_INCLUDE_DIRS})
    target_compile_definitions(engine_server_test PRIVATE UNICODE _UNICODE)
    target_include_directories(engine_server_test PRIVATE
        ${LAME_INCLUDE} ${EBUR128_INCLUDE})   # stream-record R1: recorder deps
    target_link_libraries(engine_server_test PRIVATE
        ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
        ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB}
        ${LAME_LIB} ${EBUR128_LIB}            # stream-record R1: recorder deps
        ${WAVPACK_LIB} wininet winmm ole32 advapi32)
    add_test(NAME engine_server_test COMMAND engine_server_test)
    set_tests_properties(engine_server_test PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77)
endif()

# remote_player_test (experimental-detachengine, F3): the interface's two players
# side by side, on both systems. Skipped (77) where there is no audio device.
if(WIN32)
    set(ENGINE_PLATFORM_SOURCES
        ${CMAKE_SOURCE_DIR}/src/platform/win/LocalEndpointWin.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/PluginLoaderWin.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/HttpWinInet.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/win/CdIoWin.cpp)
    set(ENGINE_PLATFORM_LIBS wininet winmm ole32 advapi32)
else()
    set(ENGINE_PLATFORM_SOURCES
        ${CMAKE_SOURCE_DIR}/src/platform/linux/LocalEndpointUnix.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/linux/PluginLoaderPosix.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/linux/HttpCurl.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/linux/CdIoSgIo.cpp)
    set(ENGINE_PLATFORM_LIBS remoct_curl pthread dl m)
endif()
add_executable(remote_player_test
    remote_player_test.cpp
    ${CMAKE_SOURCE_DIR}/src/RemotePlayer.cpp
    ${CMAKE_SOURCE_DIR}/src/Engine.cpp
    ${CMAKE_SOURCE_DIR}/src/Playlists.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistStore.cpp
    ${CMAKE_SOURCE_DIR}/src/CdDeck.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaybackServices.cpp
    ${CMAKE_SOURCE_DIR}/src/EngineServer.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioManager.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${ENGINE_PLATFORM_SOURCES}
)
target_include_directories(remote_player_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE} ${VORBIS_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS} ${LAME_INCLUDE} ${EBUR128_INCLUDE})
target_compile_definitions(remote_player_test PRIVATE UNICODE _UNICODE)
target_link_libraries(remote_player_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${LAME_LIB} ${EBUR128_LIB}
    ${WAVPACK_LIB} ${ENGINE_PLATFORM_LIBS})
add_test(NAME remote_player_test COMMAND remote_player_test)
set_tests_properties(remote_player_test PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

# remote_silence_test (experimental-detachengine, F5): an interface whose engine is
# slow, says goodbye or falls silent. The engine is an imitation; no audio.
get_target_property(REMOTE_SILENCE_SOURCES remote_player_test SOURCES)
list(REMOVE_ITEM REMOTE_SILENCE_SOURCES remote_player_test.cpp)
add_executable(remote_silence_test remote_silence_test.cpp ${REMOTE_SILENCE_SOURCES})
get_target_property(REMOTE_SILENCE_INCLUDES remote_player_test INCLUDE_DIRECTORIES)
target_include_directories(remote_silence_test PRIVATE ${REMOTE_SILENCE_INCLUDES})
target_compile_definitions(remote_silence_test PRIVATE UNICODE _UNICODE)
get_target_property(REMOTE_SILENCE_LIBS remote_player_test LINK_LIBRARIES)
target_link_libraries(remote_silence_test PRIVATE ${REMOTE_SILENCE_LIBS})
add_test(NAME remote_silence_test COMMAND remote_silence_test)
set_tests_properties(remote_silence_test PROPERTIES TIMEOUT 300)

# engine_cd_test (experimental-detachengine, F4): a CD in the engine, with an
# imitation of a drive. It defines core::cdio() itself, so the real one stays out.
set(ENGINE_PLATFORM_SOURCES_NO_CD ${ENGINE_PLATFORM_SOURCES})
list(FILTER ENGINE_PLATFORM_SOURCES_NO_CD EXCLUDE REGEX "CdIo")
add_executable(engine_cd_test
    engine_cd_test.cpp
    ${CMAKE_SOURCE_DIR}/src/RemotePlayer.cpp
    ${CMAKE_SOURCE_DIR}/src/Engine.cpp
    ${CMAKE_SOURCE_DIR}/src/Playlists.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistStore.cpp
    ${CMAKE_SOURCE_DIR}/src/CdDeck.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaybackServices.cpp
    ${CMAKE_SOURCE_DIR}/src/EngineServer.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioManager.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${CMAKE_SOURCE_DIR}/src/MBLookup.cpp
    ${ENGINE_PLATFORM_SOURCES_NO_CD}
)
target_include_directories(engine_cd_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE} ${VORBIS_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS} ${LAME_INCLUDE} ${EBUR128_INCLUDE})
target_compile_definitions(engine_cd_test PRIVATE UNICODE _UNICODE)
target_link_libraries(engine_cd_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${LAME_LIB} ${EBUR128_LIB}
    ${WAVPACK_LIB} ${ENGINE_PLATFORM_LIBS})
add_test(NAME engine_cd_test COMMAND engine_cd_test)
set_tests_properties(engine_cd_test PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

# cd_deck_test: the CD beside the playlist (CdDeck) through the REAL AudioManager, with
# imitations of two drives and three discs. Always the silent backend, in every build.
add_executable(cd_deck_test
    cd_deck_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CdDeck.cpp
    ${CMAKE_SOURCE_DIR}/src/MBLookup.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioManager.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
    ${PLUGINLOADER_IMPL}
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${HTTP_IMPL}
)
target_include_directories(cd_deck_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${LAME_INCLUDE} ${EBUR128_INCLUDE} ${TAGLIB_INCLUDE_DIRS})
target_compile_definitions(cd_deck_test PRIVATE UNICODE _UNICODE
    MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL)
target_link_libraries(cd_deck_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${LAME_LIB} ${EBUR128_LIB} ${WAVPACK_LIB}
    ${PLUGINLOADER_LIBS} ${HTTP_LIBS})
if(WIN32)
    target_link_libraries(cd_deck_test PRIVATE winmm ole32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(cd_deck_test PRIVATE Threads::Threads m)
endif()
add_test(NAME cd_deck_test COMMAND cd_deck_test)
set_tests_properties(cd_deck_test PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)

# playlist_start_test: the start of the program with the playlists (PlaylistStart.h): the
# one list of an older version is taken over, an older version runs in between, and an end
# by force between any two steps. Linked like cd_deck_test, whose CdDeck it needs, plus the
# settings file, in a folder of its own.
get_target_property(PLAYLIST_START_SOURCES cd_deck_test SOURCES)
list(REMOVE_ITEM PLAYLIST_START_SOURCES cd_deck_test.cpp)
add_executable(playlist_start_test
    playlist_start_test.cpp
    ${PLAYLIST_START_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/Playlists.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistStore.cpp
    ${CMAKE_SOURCE_DIR}/src/Config.cpp
    ${SECRET_IMPL}
)
foreach(prop INCLUDE_DIRECTORIES COMPILE_DEFINITIONS LINK_LIBRARIES)
    get_target_property(PLAYLIST_START_PROP cd_deck_test ${prop})
    set_target_properties(playlist_start_test PROPERTIES ${prop} "${PLAYLIST_START_PROP}")
endforeach()
target_link_libraries(playlist_start_test PRIVATE ${SECRET_LIBS})
add_test(NAME playlist_start_test COMMAND playlist_start_test)
set_tests_properties(playlist_start_test PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

# cd_rip_result_test: the REAL CDRipper with an imitation drive: the written samples
# against the disc, and which tracks it calls clean. core::http() is defined in the test.
add_executable(cd_rip_result_test
    cd_rip_result_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CDRipper.cpp
    ${CMAKE_SOURCE_DIR}/src/CoverArt.cpp
    ${CMAKE_SOURCE_DIR}/src/ar_crc.cpp
    ${CMAKE_SOURCE_DIR}/src/EncoderFactory.cpp
    ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/MBLookup.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioManager.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
    ${PLUGINLOADER_IMPL}
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${CDIO_IMPL}
)
target_include_directories(cd_rip_result_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${LAME_INCLUDE} ${FLAC_INCLUDE} ${EBUR128_INCLUDE} ${TAGLIB_INCLUDE_DIRS})
target_compile_definitions(cd_rip_result_test PRIVATE UNICODE _UNICODE
    MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL)
target_link_libraries(cd_rip_result_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${LAME_LIB} ${FLAC_LIB} ${OGG_LIB} ${EBUR128_LIB} ${WAVPACK_LIB}
    ${PLUGINLOADER_LIBS} ${HTTP_LIBS})
if(WIN32)
    target_link_libraries(cd_rip_result_test PRIVATE winmm ole32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(cd_rip_result_test PRIVATE Threads::Threads m)
endif()
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(cd_rip_result_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME cd_rip_result_test COMMAND cd_rip_result_test)
set_tests_properties(cd_rip_result_test PROPERTIES TIMEOUT 180)

# cd_rip_verify_test: rip mode [B], the REAL CDRipper with an imitation drive: equal and
# different reads, unreadable and incomplete ones, and what the log says about each.
# core::cdio() and core::http() are defined in the test.
add_executable(cd_rip_verify_test
    cd_rip_verify_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CDRipper.cpp
    ${CMAKE_SOURCE_DIR}/src/CoverArt.cpp
    ${CMAKE_SOURCE_DIR}/src/ar_crc.cpp
    ${CMAKE_SOURCE_DIR}/src/EncoderFactory.cpp
    ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/MBLookup.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioManager.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
    ${PLUGINLOADER_IMPL}
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(cd_rip_verify_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${LAME_INCLUDE} ${FLAC_INCLUDE} ${EBUR128_INCLUDE} ${TAGLIB_INCLUDE_DIRS})
target_compile_definitions(cd_rip_verify_test PRIVATE UNICODE _UNICODE
    MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL)
target_link_libraries(cd_rip_verify_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${LAME_LIB} ${FLAC_LIB} ${OGG_LIB} ${EBUR128_LIB} ${WAVPACK_LIB}
    ${PLUGINLOADER_LIBS} ${HTTP_LIBS})
if(WIN32)
    target_link_libraries(cd_rip_verify_test PRIVATE winmm ole32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(cd_rip_verify_test PRIVATE Threads::Threads m)
endif()
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(cd_rip_verify_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME cd_rip_verify_test COMMAND cd_rip_verify_test)
set_tests_properties(cd_rip_verify_test PROPERTIES TIMEOUT 900)

# ── Phase 4 slice (a) - the plugin C-ABI: freeze the contract against a
# disposable plugin ──────────────────────────────────────────────────────────
# plugin_sine: a pure-C sine source built as a shared MODULE library. Compiled
# as C, so it also proves include/core/remoct_plugin.h is genuinely
# C-consumable (nothing C++ leaked across the ABI). PREFIX "" drops the "lib"
# so the loaded name is stable across platforms; the test loads it by absolute
# path, so no rpath/PATH juggling.
add_library(plugin_sine MODULE plugin_sine.c)
target_include_directories(plugin_sine PRIVATE ${CMAKE_SOURCE_DIR}/include)
set_target_properties(plugin_sine PROPERTIES PREFIX "")

# plugin_loader_test: loads plugin_sine from a REAL .dll/.so through the
# core::IPluginLoader seam + core::loadPlugin policy, drives the full lifecycle
# through the C table, and unit-tests the version gate's reject paths. Both jobs.
add_executable(plugin_loader_test
    plugin_loader_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
    ${PLUGINLOADER_IMPL}
)
target_include_directories(plugin_loader_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(plugin_loader_test PRIVATE ${PLUGINLOADER_LIBS})
# The built plugin's absolute path, resolved at generate time.
target_compile_definitions(plugin_loader_test PRIVATE
    SINE_PLUGIN_PATH="$<TARGET_FILE:plugin_sine>")
add_dependencies(plugin_loader_test plugin_sine)
add_test(NAME plugin_loader_test COMMAND plugin_loader_test)
set_tests_properties(plugin_loader_test PROPERTIES TIMEOUT 60)

# plugin_http_shim_test: the host HTTP service shim (PluginHostServices) over a
# FakeHttp - proves the RemoctHostServices table translates requests/responses,
# passes the plugin's int32_t* cancel through with ZERO bridging, honors a set
# cancel, and owns/free's the response host-side. Deterministic; both jobs. (The
# real-transport int32 cancel granularity is locked by http_cancel_test.)
add_executable(plugin_http_shim_test
    plugin_http_shim_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/HostServiceHttp.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(plugin_http_shim_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream)
add_test(NAME plugin_http_shim_test COMMAND plugin_http_shim_test)
set_tests_properties(plugin_http_shim_test PROPERTIES TIMEOUT 60)

# plugin_stream_test: the streaming source driven through the plugin C ABI - the
# in-process StreamSource adapter (remoct_stream_plugin_query) exercised via the
# raw C table AND via core::PluginSource (the driver AudioManager uses). Links the
# real StreamSource stack (like hls_pipeline_test) + the plugin host files; a
# dead-port open() fails fast so it's headless and quick. Both jobs.
# Slice c: the moved streaming stack lives in plugins/stream/; this test compiles it
# IN (the byte-identity reference D4 - the compiled-in adapter drives the SAME
# descriptor the .so exports). HostServiceHttp.cpp is added because the adapter now
# builds it from the host services (over core::http() here via HTTP_IMPL).
add_executable(plugin_stream_test
    plugin_stream_test.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/StreamPluginAdapter.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/HostServiceHttp.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/StreamSource.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartRadio.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartIdentity.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartNowPlayingSM.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartDeepLog.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${HTTP_IMPL}
)
target_include_directories(plugin_stream_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream ${FDKAAC_INCLUDE} ${STREAM_CODEC_INCLUDES})
target_link_libraries(plugin_stream_test PRIVATE ${FDKAAC_LIB} ${STREAM_CODEC_LIBS} ${HTTP_LIBS}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:m>)
add_test(NAME plugin_stream_test COMMAND plugin_stream_test)
set_tests_properties(plugin_stream_test PROPERTIES TIMEOUT 60)

# plugin_hls_parity_test (Phase 4 slice d - the identical-to-compiled-in gate):
# runs identical synthetic HLS/ADTS through the REAL host HTTP service crossing
# (FakeHttp -> core::HostServices table -> plugin HostServiceHttp -> StreamSource)
# twice compiled-in (remoct_stream_plugin_query, D4) and once through the LOADED
# remoct_stream.{so,dll} (core::loadPlugin), asserting byte-identical PCM. It links
# the plugin stack compiled-in (the reference) + the plugin host + the loader, and
# depends on remoct_stream for the .so path. NO HTTP_IMPL: FakeHttp is the IHttp,
# so core::http() is never odr-used (proving the plugin needs no host transport).
add_executable(plugin_hls_parity_test
    plugin_hls_parity_test.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/StreamPluginAdapter.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/HostServiceHttp.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/StreamSource.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartRadio.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartIdentity.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartNowPlayingSM.cpp
    ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartDeepLog.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHost.cpp
    ${PLUGINLOADER_IMPL}
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(plugin_hls_parity_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream ${FDKAAC_INCLUDE} ${STREAM_CODEC_INCLUDES})
# StreamSource's SACRED raw ICY loop (compiled-in here) needs its private raw
# transport - wininet / libcurl - NOT the core::IHttp seam (which stays out: HTTP
# crosses via the FakeHttp->HostServices table). Same libs the plugin target links.
target_link_libraries(plugin_hls_parity_test PRIVATE ${FDKAAC_LIB} ${STREAM_CODEC_LIBS} ${PLUGINLOADER_LIBS}
    $<$<PLATFORM_ID:Windows>:wininet>
    $<$<PLATFORM_ID:Linux>:remoct_curl>
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:m> $<$<PLATFORM_ID:Linux>:pthread>)
target_compile_definitions(plugin_hls_parity_test PRIVATE
    REMOCT_STREAM_PATH="$<TARGET_FILE:remoct_stream>")
add_dependencies(plugin_hls_parity_test remoct_stream)
add_test(NAME plugin_hls_parity_test COMMAND plugin_hls_parity_test)
set_tests_properties(plugin_hls_parity_test PROPERTIES TIMEOUT 90)


# rip-encoder-seam - the byte-identity oracle. The reference arm is the
# pre-seam inline FLAC/LAME sequence frozen verbatim in the test; the seam arm
# is FlacEncoder/Mp3Encoder (the only rip-tail TUs light enough to link -
# CDRipper's TU never links into tests). Asserts both formats' outputs are
# byte-identical on a fixed deterministic PCM fixture, both platforms. This
# machine-enforces the transliteration; the Joan Osborne hardware gate remains
# the integration oracle.
add_executable(rip_encoder_seam_test
    rip_encoder_seam_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
)
target_include_directories(rip_encoder_seam_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FLAC_INCLUDE} ${LAME_INCLUDE})
target_link_libraries(rip_encoder_seam_test PRIVATE ${FLAC_LIB} ${LAME_LIB}
    ${OGG_LIB}   # static libFLAC.a (Option C probe) needs ogg spelled out
    ${WAVPACK_LIB}   # rip-wavpack-encoder: encode + the round-trip decode
    $<$<PLATFORM_ID:Linux>:dl>   # miniaudio impl in this TU (WavPack round-trip)
    $<$<PLATFORM_ID:Linux>:pthread>
    $<$<PLATFORM_ID:Linux>:m>)
if(WIN32 AND REMOCT_STATIC_PROBE)
    # Same as the remoct target: static libFLAC.a exports plain symbols, but
    # FLAC_API defaults to dllimport (__imp_) without this define.
    target_compile_definitions(rip_encoder_seam_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME rip_encoder_seam_test COMMAND rip_encoder_seam_test)
set_tests_properties(rip_encoder_seam_test PROPERTIES TIMEOUT 60)

# encoder-bitrate-mode: the pure quality-editor logic (EncoderQuality.h axis
# cycle / snap / label - the same code the Left/Right/[M] path drives) plus the
# DigiConfig round-trip proving the eight new fields persist and that RIP and
# REC quality are INDEPENDENT storage. No UI, no codec; Config.cpp only. The
# round-trip redirects the config dir to a temp via the env var configPath()
# reads, so it can never touch the developer's real remoct.conf.
add_executable(encoder_quality_test
    encoder_quality_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Config.cpp
    ${SECRET_IMPL}   # Config.cpp -> secret::protect/unprotect
)
target_include_directories(encoder_quality_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(encoder_quality_test PRIVATE ${SECRET_LIBS})
add_test(NAME encoder_quality_test COMMAND encoder_quality_test)
set_tests_properties(encoder_quality_test PROPERTIES TIMEOUT 30)

# encoder-bitrate-mode: OpusRipEncoder CBR/VBR. Drives both modes end to end so
# the vbr=false path issues OPUS_SET_VBR(0) at runtime (the F5 guard) and the
# VBR default path is shown unchanged (run-to-run byte determinism).
add_executable(opus_mode_test
    opus_mode_test.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
)
target_include_directories(opus_mode_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus)
target_link_libraries(opus_mode_test PRIVATE
    ${OPUSENC_LIB} ${OPUS_LIB} ${OGG_LIB}
    $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
add_test(NAME opus_mode_test COMMAND opus_mode_test)
set_tests_properties(opus_mode_test PROPERTIES TIMEOUT 60)

# convert-core: the decode -> IEncoder convert engine, headless. Synthesizes
# input fixtures via makeEncoder (EncoderFactory), converts each -> each output
# through ConvertJob::convertOne, decodes the result via the SHIPPING
# LocalFileSource stack, and checks the guards + flat enumeration + tag
# carryover. Carries the LocalFileSource decode stack exactly as copy_mux_test.
add_executable(convert_core_test
    convert_core_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ConvertJob.cpp
    ${CMAKE_SOURCE_DIR}/src/ArtEmbed.cpp
    ${CMAKE_SOURCE_DIR}/src/EncoderFactory.cpp
    ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(convert_core_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FLAC_INCLUDE} ${LAME_INCLUDE} ${FDKAAC_INCLUDE}
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(convert_core_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FLAC_LIB} ${LAME_LIB} ${FDKAAC_LIB}
    ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${WAVPACK_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(convert_core_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME convert_core_test COMMAND convert_core_test)
set_tests_properties(convert_core_test PROPERTIES TIMEOUT 120)

# Files over 2 GB and 4 GB, and very long ones: length, positions, tags, conversion. On Linux
# it is built a second time with the tag stream that 32-bit systems use.
find_library(VORBISENC_LIB NAMES vorbisenc PATHS "${MSYS2_PREFIX}/lib" REQUIRED)
set(_large_file_tests large_file_test)
if(NOT WIN32)
    list(APPEND _large_file_tests large_file_stream_test)
endif()
foreach(_t ${_large_file_tests})
    add_executable(${_t}
        large_file_test.cpp
        ${CMAKE_SOURCE_DIR}/src/ConvertJob.cpp
        ${CMAKE_SOURCE_DIR}/src/ArtEmbed.cpp
        ${CMAKE_SOURCE_DIR}/src/EncoderFactory.cpp
        ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
        ${CMAKE_SOURCE_DIR}/src/WavEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/WavPackEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
        ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
        ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
        ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
        ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
        ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
        ${CMAKE_SOURCE_DIR}/src/Log.cpp
    )
    target_include_directories(${_t} PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
        ${FLAC_INCLUDE} ${LAME_INCLUDE} ${FDKAAC_INCLUDE}
        ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
        ${STREAM_CODEC_INCLUDES} ${TAGLIB_INCLUDE_DIRS})
    target_link_libraries(${_t} PRIVATE
        ${TAGLIB_LIBRARIES} ${FLAC_LIB} ${LAME_LIB} ${FDKAAC_LIB}
        ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
        ${VORBISFILE_LIB} ${VORBISENC_LIB} ${VORBIS_LIB} ${OGG_LIB} ${WAVPACK_LIB}
        $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
    if(WIN32 AND REMOCT_STATIC_PROBE)
        target_compile_definitions(${_t} PRIVATE FLAC__NO_DLL)
    endif()
    add_test(NAME ${_t} COMMAND ${_t})
    set_tests_properties(${_t} PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
endforeach()
if(NOT WIN32)
    target_compile_definitions(large_file_stream_test PRIVATE REMOCT_TAG_STREAM=1)
endif()

# CUE sheets. cue_sheet_test proves the parser (CueSheet.h) and the virtual
# track path (CuePath.h) with strings alone: header-only, nothing to link.
add_executable(cue_sheet_test cue_sheet_test.cpp)
target_include_directories(cue_sheet_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME cue_sheet_test COMMAND cue_sheet_test)

# engine_protocol_test (experimental-detachengine, B2c): the validator every
# command passes, and what counts as a change of situation. Header-only.
add_executable(engine_protocol_test engine_protocol_test.cpp)
target_include_directories(engine_protocol_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME engine_protocol_test COMMAND engine_protocol_test)

# scrobble_rule_test (experimental-detachengine): the record of what is playing
# (NowPlaying.h) and the scrobble rule (ScrobbleRule.h), which were lines of the
# UI's services function and are the engine's now. Header-only, no audio.
add_executable(scrobble_rule_test scrobble_rule_test.cpp)
target_include_directories(scrobble_rule_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME scrobble_rule_test COMMAND scrobble_rule_test)

# engine_wire_test (experimental-detachengine): the engine protocol on a byte
# stream (EngineWire.h): frames, and the six kinds of message in them. Whatever
# bytes arrive must be refused with a reason and without a throw. Header-only.
# The messages of an attached interface (experimental-detachengine, F3). Pure.
add_executable(player_wire_test player_wire_test.cpp)
target_include_directories(player_wire_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
add_test(NAME player_wire_test COMMAND player_wire_test)

add_executable(engine_wire_test engine_wire_test.cpp)
target_include_directories(engine_wire_test PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
add_test(NAME engine_wire_test COMMAND engine_wire_test)

# local_endpoint_test (experimental-detachengine, B3): the engine's own endpoint on
# the system it is built for: one listener per name, the current user only, no
# waiting for ever, a name that can be taken again.
if(WIN32)
    set(LOCAL_ENDPOINT_IMPL ${CMAKE_SOURCE_DIR}/src/platform/win/LocalEndpointWin.cpp)
else()
    set(LOCAL_ENDPOINT_IMPL ${CMAKE_SOURCE_DIR}/src/platform/linux/LocalEndpointUnix.cpp)
endif()
add_executable(local_endpoint_test local_endpoint_test.cpp ${LOCAL_ENDPOINT_IMPL})
target_include_directories(local_endpoint_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(local_endpoint_test PRIVATE $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Windows>:advapi32>)
add_test(NAME local_endpoint_test COMMAND local_endpoint_test)
set_tests_properties(local_endpoint_test PROPERTIES TIMEOUT 120)

# cue_playback_test: the resolver (CueResolve.h) and the region in the SHIPPING
# LocalFileSource, on generated audio whose samples are a counter, so a
# boundary is checked as a number: first and last sample of each track, seeks
# inside a track, and adjacent tracks on one decoder against a plain decode of
# the whole file, for WAV, FLAC, 48 kHz and MP3, plus embedded sheets. No audio
# device. The decode stack is the one convert_core_test links; FLAC and LAME
# write the fixtures.
add_executable(cue_playback_test
    cue_playback_test.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(cue_playback_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FLAC_INCLUDE} ${LAME_INCLUDE} ${FDKAAC_INCLUDE}
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(cue_playback_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FLAC_LIB} ${LAME_LIB} ${FDKAAC_LIB}
    ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${WAVPACK_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(cue_playback_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME cue_playback_test COMMAND cue_playback_test)
set_tests_properties(cue_playback_test PROPERTIES TIMEOUT 300)

# cue_playlist_test: virtual tracks as playlist rows in the REAL PlaylistManager
# and through the REAL settings file code: one row per track, no second row for
# the same track, next/previous/shuffle/repeat, M3U/PLS/XSPF written and read
# back, a folder add with and without cue_hide_sources, and the saved session,
# favourites and recents through a save and a load. Device-free.
add_executable(cue_playlist_test
    cue_playlist_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PlaylistManager.cpp
    ${CMAKE_SOURCE_DIR}/src/Config.cpp
    ${SECRET_IMPL}
)
target_include_directories(cue_playlist_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${TAGLIB_INCLUDE_DIRS} ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${WAVPACK_INCLUDE})
target_link_libraries(cue_playlist_test PRIVATE ${TAGLIB_LIBRARIES} ${SECRET_LIBS})
add_test(NAME cue_playlist_test COMMAND cue_playlist_test)
set_tests_properties(cue_playlist_test PROPERTIES TIMEOUT 120)

# cue_export_test: a cue track as a convert source (track export) through the
# SHIPPING ConvertJob::convertOne: the written file holds exactly the track's
# samples, is named after the track, carries the sheet's words as tags and not
# the embedded sheet. Same link set as convert_core_test.
add_executable(cue_export_test
    cue_export_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ConvertJob.cpp
    ${CMAKE_SOURCE_DIR}/src/ArtEmbed.cpp
    ${CMAKE_SOURCE_DIR}/src/EncoderFactory.cpp
    ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(cue_export_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FLAC_INCLUDE} ${LAME_INCLUDE} ${FDKAAC_INCLUDE}
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(cue_export_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FLAC_LIB} ${LAME_LIB} ${FDKAAC_LIB}
    ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${WAVPACK_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(cue_export_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME cue_export_test COMMAND cue_export_test)
set_tests_properties(cue_export_test PROPERTIES TIMEOUT 120)

# art-embed-shared: embedded-art carryover (reader + convert-side writer) + the
# RG/AR text-tag completeness matrix through convertOne. Same decode/encode link
# set as convert_core_test, plus ArtEmbed.cpp.
add_executable(art_embed_test
    art_embed_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ArtEmbed.cpp
    ${CMAKE_SOURCE_DIR}/src/ConvertJob.cpp
    ${CMAKE_SOURCE_DIR}/src/EncoderFactory.cpp
    ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(art_embed_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FLAC_INCLUDE} ${LAME_INCLUDE} ${FDKAAC_INCLUDE}
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(art_embed_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FLAC_LIB} ${LAME_LIB} ${FDKAAC_LIB}
    ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${WAVPACK_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(art_embed_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME art_embed_test COMMAND art_embed_test)
set_tests_properties(art_embed_test PROPERTIES TIMEOUT 120)

# stream-record R1 - the frozen StreamRecorder engine contract, headless-proven
# BEFORE any UI exists (probe-first). Synthetic f32 PCM through capture() (the
# audio-thread entry) + scripted onTitle() splits, real Mp3Encoder/
# OpusRipEncoder output read back with TagLib: frame-exact split boundaries,
# partial marking, both tag dialects (RG TXXX / R128 Q7.8), per-cut ReplayGain,
# timestamp-fallback naming, split-off single file, the ring-overflow honesty
# counter (drops counted + accounted, file stays valid), parseNowPlaying edges.
# CDRipper's TU stays out (the norm): sanitizePathComponent lives in
# StringUtils.h and the recorder takes its output dir from the caller.
add_executable(stream_record_test
    stream_record_test.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp   # aac-m4a-encoder: makeRecEncoder M4A case
)
target_include_directories(stream_record_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${LAME_INCLUDE} ${EBUR128_INCLUDE} ${FDKAAC_INCLUDE}
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(stream_record_test PRIVATE
    ${TAGLIB_LIBRARIES} ${LAME_LIB} ${EBUR128_LIB} ${FDKAAC_LIB}
    ${OPUSENC_LIB} ${OPUS_LIB} ${OGG_LIB}
    $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
add_test(NAME stream_record_test COMMAND stream_record_test)
set_tests_properties(stream_record_test PROPERTIES TIMEOUT 120)

# copy_mux_test - abi-cluster slice B: FrameSync unit contract + the ADTS->M4A
# mux writer round-tripped through the app's OWN decode path (LocalFileSource
# over the FDK MP4 backend - the in-tree oracle). Real FDK-encoded ADTS in
# (hls_fixture's encodeAdtsSine), a recorder copy-pump cut out, frame-exact
# sample count + TagLib::MP4 tag read-back. Carries the LocalFileSource decode
# stack exactly as mp3_rg_read_test does.
add_executable(copy_mux_test
    copy_mux_test.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(copy_mux_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${LAME_INCLUDE} ${EBUR128_INCLUDE} ${FDKAAC_INCLUDE}
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(copy_mux_test PRIVATE
    ${TAGLIB_LIBRARIES} ${LAME_LIB} ${EBUR128_LIB} ${FDKAAC_LIB}
    ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${WAVPACK_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
add_test(NAME copy_mux_test COMMAND copy_mux_test)
set_tests_properties(copy_mux_test PROPERTIES TIMEOUT 120)

# mp3-rg-read - the MP3 ReplayGain read contract. A REAL Mp3Encoder fixture
# tagged in all three shapes (the legacy RE-MOCT "KEY=value"-in-description
# blob, the standard desc/value TXXX, lowercase desc) + untagged, read back
# through the REAL LocalFileSource::open() metadata path. Pins the read
# across the legacy AND standard shapes so the follow-up write-shape fix
# cannot silently break read-back (the seam-oracle move on a tag dialect).
add_executable(mp3_rg_read_test
    mp3_rg_read_test.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
)
target_include_directories(mp3_rg_read_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${LAME_INCLUDE} ${FDKAAC_INCLUDE}
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(mp3_rg_read_test PRIVATE
    ${TAGLIB_LIBRARIES} ${LAME_LIB} ${FDKAAC_LIB}
    ${OPUSFILE_LIB} ${OPUS_LIB} ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB}
    ${WAVPACK_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
add_test(NAME mp3_rg_read_test COMMAND mp3_rg_read_test)
set_tests_properties(mp3_rg_read_test PROPERTIES TIMEOUT 60)

# osmedia-seam - the OS media routing + marshal + seek-coalescing contract
# (header-only cores, no platform/curses/audio deps): SeekCoalescer's abs/rel
# lanes incl the absolute-drag regression gate, and MediaRouter's split sink +
# off-thread marshal.
add_executable(media_control_test media_control_test.cpp)
target_include_directories(media_control_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(media_control_test PRIVATE
    $<$<PLATFORM_ID:Linux>:pthread>)
add_test(NAME media_control_test COMMAND media_control_test)

# radio-art-refresh-fix - the time-bounded art negative cache (header-only,
# no deps): rate-limits within the TTL, self-heals at it, wrap-safe ticks.
add_executable(art_miss_cache_test art_miss_cache_test.cpp)
target_include_directories(art_miss_cache_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME art_miss_cache_test COMMAND art_miss_cache_test)
set_tests_properties(art_miss_cache_test PROPERTIES TIMEOUT 30)

# batch-r128 - the GainScan engine contract: the same sine through the four
# production encoders, then the REAL engine over the folder (dialect tags,
# cross-format gain agreement, skip/force, the legacy-blob MP3 heal, wav
# note, error isolation, cancel-leaves-whole-files). The artifact-parity leg
# (vs the retained rip artifacts) runs locally via GAIN_SCAN_ARTIFACTS.
add_executable(gain_scan_test
    gain_scan_test.cpp
    ${CMAKE_SOURCE_DIR}/src/GainScan.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
    ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackEncoder.cpp
)
target_include_directories(gain_scan_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FLAC_INCLUDE} ${LAME_INCLUDE} ${EBUR128_INCLUDE} ${FDKAAC_INCLUDE}
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(gain_scan_test PRIVATE
    ${TAGLIB_LIBRARIES} ${EBUR128_LIB} ${FLAC_LIB} ${LAME_LIB}
    ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB}
    ${WAVPACK_LIB} ${FDKAAC_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(gain_scan_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME gain_scan_test COMMAND gain_scan_test)
set_tests_properties(gain_scan_test PROPERTIES TIMEOUT 300)

# aac-m4a-encoder - the M4aEncoder + Mp4Mux contract, headless. Encode a
# frequency-stepped PCM fixture (VBR + CBR) via M4aEncoder, open the .m4a through
# the SHIPPING AacDecoder/custom-backend stack, assert length + seek (25/50/75%
# thirds - the sample-table gate), tags/covr/ReplayGain round-trip (the ---- RG
# read via PropertyMap - plan F3), and the ENOSPC finalize=false path. The decode
# stack + its libs mirror copy_mux_test; the TU provides the miniaudio impl.
add_executable(m4a_encoder_test
    m4a_encoder_test.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(m4a_encoder_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(m4a_encoder_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB}
    ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${WAVPACK_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
add_test(NAME m4a_encoder_test COMMAND m4a_encoder_test)
set_tests_properties(m4a_encoder_test PROPERTIES TIMEOUT 120)

# disc-tag (release/disc picker P5) - the disc number written into each taggable
# container and read back by the SHIPPING scanner. Links the real encoders (a tag
# in a fake container proves nothing about the tagger) and LibraryScanner.cpp, so
# assertion (C) is scanCollection() itself rather than a re-implementation of it.
# Deliberately does NOT link CDRipper.cpp: the writer under test is DiscTag.h,
# which tagFile calls, and pulling the rip TU in would drag CD I/O and the HTTP
# seam into a test that touches neither. Both matrix jobs.
add_executable(disc_tag_test
    disc_tag_test.cpp
    ${CMAKE_SOURCE_DIR}/src/LibraryScanner.cpp
    ${CMAKE_SOURCE_DIR}/src/EncoderFactory.cpp
    ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(disc_tag_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FLAC_INCLUDE} ${LAME_INCLUDE} ${FDKAAC_INCLUDE}
    ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${TAGLIB_INCLUDE_DIRS})
target_link_libraries(disc_tag_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FLAC_LIB} ${LAME_LIB} ${FDKAAC_LIB}
    ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBIS_LIB} ${OGG_LIB} ${WAVPACK_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(disc_tag_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME disc_tag_test COMMAND disc_tag_test)
set_tests_properties(disc_tag_test PROPERTIES TIMEOUT 120)

# disc-pick (release/disc picker P3 part 1) - the medium identification and the
# three surfaces that now report an ASSUMED disc instead of falling back to 1 in
# silence. Fixtures are the two real discs (FFXI PREMIUM BOX, Mellon Collie), so
# no drive is needed. MBLookup.h's free functions are header-only with no
# dependency beyond std, so this target links nothing at all. Both matrix jobs.
add_executable(disc_pick_test disc_pick_test.cpp)
target_include_directories(disc_pick_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME disc_pick_test COMMAND disc_pick_test)
set_tests_properties(disc_pick_test PROPERTIES TIMEOUT 60)

# The free-text cover-art candidate rows. Header-only like disc_pick_test, plus
# lib/ for the vendored json.hpp that ArtCandidatesJson.h parses with. Fixtures
# are captured real API responses, so no network at test time.
add_executable(art_candidates_test art_candidates_test.cpp)
target_include_directories(art_candidates_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/lib)
add_test(NAME art_candidates_test COMMAND art_candidates_test)
set_tests_properties(art_candidates_test PROPERTIES TIMEOUT 60)

# ── Text on screen and text typed in ────────────────────────────────────────
# Character widths against the renderer's own table: PDCursesMod's on Windows (the
# reason this one links it), the C library's elsewhere.
if(NOT WIN32 OR TARGET pdcurses_wingui)
    add_executable(width_table_test width_table_test.cpp)
    target_include_directories(width_table_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    if(WIN32)
        target_link_libraries(width_table_test PRIVATE pdcurses_wingui)
    endif()
    add_test(NAME width_table_test COMMAND width_table_test)
endif()

# The keys as terminals send them, PuTTY's among them. PDCursesMod gets keys from Windows
# and has no sequences.
if(UNIX)
    add_executable(terminal_keys_test terminal_keys_test.cpp)
    target_include_directories(terminal_keys_test PRIVATE
        ${CMAKE_SOURCE_DIR}/include /usr/include/ncursesw)
    target_link_libraries(terminal_keys_test PRIVATE ${NCURSESW_LIB})
    add_test(NAME terminal_keys_test COMMAND terminal_keys_test)
    set_tests_properties(terminal_keys_test PROPERTIES TIMEOUT 120)
endif()

# Typing into the tag editor, the input bar and the searches, and saving tags.
add_executable(text_input_test text_input_test.cpp)
target_include_directories(text_input_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${TAGLIB_INCLUDE_DIRS})
target_compile_definitions(text_input_test PRIVATE
    UIMANAGER_CPP="${CMAKE_SOURCE_DIR}/src/UIManager.cpp")
target_link_libraries(text_input_test PRIVATE ${TAGLIB_LIBRARIES})
add_test(NAME text_input_test COMMAND text_input_test)

# The progress row and the ? pane: pure layout, checked at every width.
add_executable(progress_row_test progress_row_test.cpp)
target_include_directories(progress_row_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME progress_row_test COMMAND progress_row_test)

add_executable(help_keys_test help_keys_test.cpp)
target_include_directories(help_keys_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(help_keys_test PRIVATE
    UIMANAGER_CPP="${CMAKE_SOURCE_DIR}/src/UIManager.cpp")
add_test(NAME help_keys_test COMMAND help_keys_test)

# Our patches in the vendored PDCursesMod. Compiles its refresh.c against a recorder,
# so it runs on Linux too, where the library itself is not built.
add_executable(pdcurses_patch_test pdcurses_patch_test.c)
target_include_directories(pdcurses_patch_test PRIVATE ${CMAKE_SOURCE_DIR}/lib/pdcursesmod)
target_compile_definitions(pdcurses_patch_test PRIVATE PDC_WIDE PDC_FORCE_UTF8
    PDC_DIR="${CMAKE_SOURCE_DIR}/lib/pdcursesmod")
target_compile_options(pdcurses_patch_test PRIVATE -w)
add_test(NAME pdcurses_patch_test COMMAND pdcurses_patch_test)

# The vendored miniaudio (lib/MINIAUDIO.md): our patch, and what its decoders give.
add_executable(vendored_audio_test
    vendored_audio_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FlacEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp)
target_include_directories(vendored_audio_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${FLAC_INCLUDE} ${LAME_INCLUDE})
target_compile_definitions(vendored_audio_test PRIVATE
    MINIAUDIO_H="${CMAKE_SOURCE_DIR}/lib/miniaudio.h")
target_link_libraries(vendored_audio_test PRIVATE
    ${FLAC_LIB} ${LAME_LIB} ${OGG_LIB}
    $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(vendored_audio_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME vendored_audio_test COMMAND vendored_audio_test)
set_tests_properties(vendored_audio_test PROPERTIES TIMEOUT 120)

# ── No test sees the user's own files ───────────────────────────────────────
# Temp, config and state folders point into the build tree for every test above.
# The tests that touch such files also redirect themselves (private_temp.h), so
# starting one by hand is safe as well.
set(_remoct_test_home "${CMAKE_BINARY_DIR}/test-home")
file(MAKE_DIRECTORY "${_remoct_test_home}")
get_property(_remoct_all_tests DIRECTORY . PROPERTY TESTS)
foreach(_t IN LISTS _remoct_all_tests)
    foreach(_v TMP TEMP TMPDIR APPDATA HOME XDG_STATE_HOME XDG_CONFIG_HOME)
        set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT "${_v}=${_remoct_test_home}")
    endforeach()
endforeach()

# ── The grouping target: `cmake --build build --target remoct_tests` ─────────
# What install.sh --tests-only builds. Rather than list forty-odd names here -
# a list that would go stale the first time a slice forgets to update it - ask
# the directory what it just defined. Every test added below this point joins
# automatically, with nothing to remember.
#
# Queried BEFORE the custom target is created, so remoct_tests cannot end up
# depending on itself. plugin_sine is deliberately included: it is a fixture
# plugin_loader_test loads at runtime, not a test of its own.
#
# This pulls in remoct_stream too (plugin_hls_parity_test links the real
# module), but NOT the remoct binary - so --tests-only builds the test tools
# and the one plugin they exercise, and leaves the player unbuilt.
get_property(_remoct_test_targets DIRECTORY . PROPERTY BUILDSYSTEM_TARGETS)
add_custom_target(remoct_tests)
add_dependencies(remoct_tests ${_remoct_test_targets})

# 1.6.5: what a stream really carries, answers with wrong types, titles without an encoding.
foreach(_t audio_sniff_test ts_audio_test radio_text_test radio_row_test pcm_ring_test hls_playlist_test)
    add_executable(${_t} ${_t}.cpp)
    target_include_directories(${_t} PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/plugins/stream)
    add_test(NAME ${_t} COMMAND ${_t})
endforeach()
target_link_libraries(pcm_ring_test PRIVATE $<$<PLATFORM_ID:Linux>:pthread>)
# Radio in FLAC, Ogg, fMP4 and encrypted HLS. audio_fixtures.h makes the audio with the real encoders.
set(_radio_tests ogg_flac_test mp4_audio_test stream_formats_test stream_compat_test stream_start_test hls_pieces_test)
if(REMOCT_OPENSSL_FOUND)                                     # Linux: incomplete certificate chains
    list(APPEND _radio_tests tls_chain_test)
    add_executable(tls_chain_shipped_test tls_chain_shipped_test.cpp)
    target_include_directories(tls_chain_shipped_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
    target_link_libraries(tls_chain_shipped_test PRIVATE ${HTTP_LIBS})
    add_test(NAME tls_chain_shipped_test COMMAND tls_chain_shipped_test)
endif()
foreach(_t ${_radio_tests})
    set(_src ${_t}.cpp)
    if(_t MATCHES "^(stream|tls|hls)_")
        list(APPEND _src ${CMAKE_SOURCE_DIR}/plugins/stream/StreamSource.cpp ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartRadio.cpp
            ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartIdentity.cpp ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartNowPlayingSM.cpp
            ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartDeepLog.cpp ${CMAKE_SOURCE_DIR}/src/Log.cpp ${HTTP_IMPL})
    endif()
    add_executable(${_t} ${_src})
    target_include_directories(${_t} PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream
        ${FDKAAC_INCLUDE} ${STREAM_CODEC_INCLUDES} ${FLAC_INCLUDE} ${LAME_INCLUDE})
    target_link_libraries(${_t} PRIVATE ${FLAC_LIB} ${LAME_LIB} ${VORBISENC_LIB} ${STREAM_CODEC_LIBS} ${FDKAAC_LIB} ${HTTP_LIBS}
        $<$<PLATFORM_ID:Windows>:ws2_32> $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:pthread> $<$<PLATFORM_ID:Linux>:m>)
    if(WIN32 AND REMOCT_STATIC_PROBE)
        target_compile_definitions(${_t} PRIVATE FLAC__NO_DLL)
    endif()
    if(_t STREQUAL "tls_chain_test")
        target_compile_definitions(${_t} PRIVATE REMOCT_TLS_CHAIN_TEST)   # lets it use servers on 127.0.0.1
    endif()
    add_test(NAME ${_t} COMMAND ${_t})
    set_tests_properties(${_t} PROPERTIES TIMEOUT 900)
endforeach()
foreach(_t icy_codec_test icy_recovery_test)
    add_executable(${_t} ${_t}.cpp
        ${CMAKE_SOURCE_DIR}/plugins/stream/StreamSource.cpp ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartRadio.cpp
        ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartIdentity.cpp ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartNowPlayingSM.cpp
        ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartDeepLog.cpp ${CMAKE_SOURCE_DIR}/src/Log.cpp ${HTTP_IMPL})
    target_include_directories(${_t} PRIVATE
        ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream ${FDKAAC_INCLUDE} ${STREAM_CODEC_INCLUDES})
    target_link_libraries(${_t} PRIVATE ${FDKAAC_LIB} ${STREAM_CODEC_LIBS} ${HTTP_LIBS}
        $<$<PLATFORM_ID:Windows>:ws2_32> $<$<PLATFORM_ID:Linux>:dl> $<$<PLATFORM_ID:Linux>:m>)
    add_test(NAME ${_t} COMMAND ${_t})
    set_tests_properties(${_t} PROPERTIES TIMEOUT 600)
endforeach()
add_executable(iheart_answers_test iheart_answers_test.cpp ${CMAKE_SOURCE_DIR}/plugins/stream/IHeartRadio.cpp ${HTTP_IMPL})
target_include_directories(iheart_answers_test PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib ${CMAKE_SOURCE_DIR}/plugins/stream)
target_link_libraries(iheart_answers_test PRIVATE ${HTTP_LIBS})
add_test(NAME iheart_answers_test COMMAND iheart_answers_test)
add_executable(listenbrainz_text_test listenbrainz_text_test.cpp ${CMAKE_SOURCE_DIR}/src/ListenBrainz.cpp ${CMAKE_SOURCE_DIR}/src/Log.cpp ${HTTP_IMPL})
target_include_directories(listenbrainz_text_test PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
target_link_libraries(listenbrainz_text_test PRIVATE ${HTTP_LIBS})
add_test(NAME listenbrainz_text_test COMMAND listenbrainz_text_test)

# The version text names what the program was built for. What CMake says about the
# target is compared with what include/BuildTarget.h makes of the compiler's macros.
set(_expect "")
if(WIN32)
    set(_expect "win")
elseif(APPLE)
    set(_expect "mac")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_expect "linux")
endif()
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _cpu)
if(_cpu MATCHES "^(x86_64|amd64|x64)$" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    string(APPEND _expect "-x64")
elseif(_cpu MATCHES "^(aarch64|arm64)$" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    string(APPEND _expect "-arm64")
elseif(CMAKE_CXX_LIBRARY_ARCHITECTURE STREQUAL "arm-linux-gnueabihf")
    string(APPEND _expect "-armhf")
else()
    set(_expect "")     # nothing to compare with
endif()
add_executable(build_target_test build_target_test.cpp)
target_include_directories(build_target_test PRIVATE ${CMAKE_SOURCE_DIR}/include)
if(_expect)
    target_compile_definitions(build_target_test PRIVATE REMOCT_EXPECT_TARGET="${_expect}")
endif()
add_test(NAME build_target_test COMMAND build_target_test $<TARGET_FILE:remoct>)

# audio_output_test: what leaves the REAL AudioManager for the sound device: volume of a
# file, a CD and a radio stream, opening of the device (accepted, converted, refused), and
# every sample of two files in a row. AudioManager.cpp is compiled inside the test, which
# also defines the drive, the radio plugin and HTTP. Always the silent backend.
add_executable(audio_output_test
    audio_output_test.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(audio_output_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${LAME_INCLUDE} ${FLAC_INCLUDE} ${EBUR128_INCLUDE} ${TAGLIB_INCLUDE_DIRS})
target_compile_definitions(audio_output_test PRIVATE UNICODE _UNICODE
    MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL)
target_link_libraries(audio_output_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBISENC_LIB} ${VORBIS_LIB} ${LAME_LIB} ${FLAC_LIB} ${OGG_LIB} ${EBUR128_LIB} ${WAVPACK_LIB})
if(WIN32)
    target_link_libraries(audio_output_test PRIVATE winmm ole32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(audio_output_test PRIVATE Threads::Threads m)
endif()
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(audio_output_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME audio_output_test COMMAND audio_output_test)
set_tests_properties(audio_output_test PROPERTIES TIMEOUT 120)

# audio_threads_test: what the audio thread and the program's own thread share in AudioManager.
# AudioManager.cpp is compiled inside the test. Always the silent backend. Its last part is for a
# build with -fsanitize=thread.
add_executable(audio_threads_test
    audio_threads_test.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(audio_threads_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${LAME_INCLUDE} ${FLAC_INCLUDE} ${EBUR128_INCLUDE} ${TAGLIB_INCLUDE_DIRS})
target_compile_definitions(audio_threads_test PRIVATE UNICODE _UNICODE
    MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL)
target_link_libraries(audio_threads_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBISENC_LIB} ${VORBIS_LIB} ${LAME_LIB} ${FLAC_LIB} ${OGG_LIB} ${EBUR128_LIB} ${WAVPACK_LIB})
if(WIN32)
    target_link_libraries(audio_threads_test PRIVATE winmm ole32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(audio_threads_test PRIVATE Threads::Threads m)
endif()
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(audio_threads_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME audio_threads_test COMMAND audio_threads_test)
set_tests_properties(audio_threads_test PROPERTIES TIMEOUT 120)

# cd_bpm_test: the BPM of a CD, once for each window, never one of the track, position or file
# before. AudioManager.cpp is compiled inside the test, which also defines the drive and HTTP.
# Always the silent backend.
add_executable(cd_bpm_test
    cd_bpm_test.cpp
    ${CMAKE_SOURCE_DIR}/src/StreamRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/MuxWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp3Encoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusRipEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/M4aEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginSource.cpp
    ${CMAKE_SOURCE_DIR}/src/PluginHostServices.cpp
    ${CMAKE_SOURCE_DIR}/src/CDSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(cd_bpm_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${LAME_INCLUDE} ${FLAC_INCLUDE} ${EBUR128_INCLUDE} ${TAGLIB_INCLUDE_DIRS})
target_compile_definitions(cd_bpm_test PRIVATE UNICODE _UNICODE
    MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL)
target_link_libraries(cd_bpm_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBISENC_LIB} ${VORBIS_LIB} ${LAME_LIB} ${FLAC_LIB} ${OGG_LIB} ${EBUR128_LIB} ${WAVPACK_LIB})
if(WIN32)
    target_link_libraries(cd_bpm_test PRIVATE winmm ole32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(cd_bpm_test PRIVATE Threads::Threads m)
endif()
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(cd_bpm_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME cd_bpm_test COMMAND cd_bpm_test)
set_tests_properties(cd_bpm_test PROPERTIES TIMEOUT 120)

# The MusicBrainz lookup, the REAL MBLookup with an imitation service: busy, silent and late
# answers, a disc nobody knows, cancelling. core::http() is defined in the test.
add_executable(mb_lookup_test
    mb_lookup_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MBLookup.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(mb_lookup_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib)
if(NOT WIN32)
    target_link_libraries(mb_lookup_test PRIVATE Threads::Threads)
endif()
add_test(NAME mb_lookup_test COMMAND mb_lookup_test)
set_tests_properties(mb_lookup_test PROPERTIES TIMEOUT 240)
# resampler_test: the converter between sample rates: quality, exact length and seeks, cost.
add_executable(resampler_test
    resampler_test.cpp
    ${CMAKE_SOURCE_DIR}/src/LocalFileSource.cpp
    ${CMAKE_SOURCE_DIR}/src/AacDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/OpusDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/WavPackDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/VorbisDecoder.cpp
    ${CMAKE_SOURCE_DIR}/src/CustomBackends.cpp
    ${CMAKE_SOURCE_DIR}/src/Mp4Chapters.cpp
    ${CMAKE_SOURCE_DIR}/src/Log.cpp
)
target_include_directories(resampler_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/lib
    ${FDKAAC_INCLUDE} ${OPUS_INCLUDE} ${OPUS_INCLUDE}/opus ${WAVPACK_INCLUDE}
    ${LAME_INCLUDE} ${FLAC_INCLUDE} ${EBUR128_INCLUDE} ${TAGLIB_INCLUDE_DIRS})
target_compile_definitions(resampler_test PRIVATE UNICODE _UNICODE
    MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL)
target_link_libraries(resampler_test PRIVATE
    ${TAGLIB_LIBRARIES} ${FDKAAC_LIB} ${OPUSENC_LIB} ${OPUSFILE_LIB} ${OPUS_LIB}
    ${VORBISFILE_LIB} ${VORBISENC_LIB} ${VORBIS_LIB} ${LAME_LIB} ${FLAC_LIB} ${OGG_LIB} ${EBUR128_LIB} ${WAVPACK_LIB})
if(WIN32)
    target_link_libraries(resampler_test PRIVATE winmm ole32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(resampler_test PRIVATE Threads::Threads m)
endif()
if(WIN32 AND REMOCT_STATIC_PROBE)
    target_compile_definitions(resampler_test PRIVATE FLAC__NO_DLL)
endif()
add_test(NAME resampler_test COMMAND resampler_test)
set_tests_properties(resampler_test PROPERTIES TIMEOUT 120)

