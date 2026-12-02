# media-common: shared code for the Astro media apps (Mixtape, Cutscene).
#   include(${CMAKE_SOURCE_DIR}/../media-common/media_common.cmake)
#   target_link_libraries(myapp media_common)
# Astro must already be added (add_subdirectory) so the `astro` target exists.
set(MEDIA_COMMON_DIR ${CMAKE_CURRENT_LIST_DIR})
add_library(media_common STATIC
  ${MEDIA_COMMON_DIR}/mc_files.c
  ${MEDIA_COMMON_DIR}/mc_tags.c
  ${MEDIA_COMMON_DIR}/mc_art.c
  ${MEDIA_COMMON_DIR}/mc_ui.c)
target_include_directories(media_common PUBLIC ${MEDIA_COMMON_DIR})
target_link_libraries(media_common PUBLIC astro)
target_compile_options(media_common PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
  -Wno-format-truncation -fsigned-char)
