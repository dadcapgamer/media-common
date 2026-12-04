# media-common

Shared code for the [Astro](https://github.com/dadcapgamer/astro) media apps: [Mixtape](https://github.com/dadcapgamer/Mixtape) (music) and [Cutscene](https://github.com/dadcapgamer/Cutscene) (video). Plain C11 on top of
Astro and SDL2; it builds for the Vita and for the desktop.

| Part | What it does |
|---|---|
| `mc_files.c` | paths, directory listing, natural sort, a `key = value` settings file |
| `mc_tags.c` | ID3v1/v2, FLAC / Vorbis comments and MP4 (iTunes) tags, embedded cover art |
| `mc_art.c` | an async image cache: a worker thread decodes, the main thread uploads (LRU) |
| `mc_ui.c` | the Folders browser, the options sheet, the Library-or-Folders chooser, and the desktop screenshot harness |
| `tools/` | the LiveArea image renderer (`make_livearea.sh`) |

Apps include it from CMake, with Astro already added:

```cmake
include(${CMAKE_SOURCE_DIR}/../media-common/media_common.cmake)
target_link_libraries(myapp media_common)
```

Fixes that both apps need belong here, not in either app. The API is documented at the top of
`mc.h`.

## Licence

MIT; see `LICENSE`.
