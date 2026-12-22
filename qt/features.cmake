# SPDX-License-Identifier: GPL-2.0
#
# Qt configuration for crab-boot (docs/QT.md): passed with -C to every Qt
# module. Only Core, Gui, Qml and Quick are wanted; everything that needs
# threads, processes, sockets, a GPU or a real file system is off.

set(CMAKE_BUILD_TYPE MinSizeRel CACHE STRING "")
# -Oz rather than MinSizeRel's -Os: the boot image is read from USB by
# iBoot, and Qt's hot paths (raster fills, glyph blits) are hand-written.
set(CMAKE_C_FLAGS_MINSIZEREL "-Oz -DNDEBUG" CACHE STRING "")
set(CMAKE_CXX_FLAGS_MINSIZEREL "-Oz -DNDEBUG" CACHE STRING "")
set(BUILD_SHARED_LIBS OFF CACHE BOOL "")
set(QT_BUILD_EXAMPLES OFF CACHE BOOL "")
set(QT_BUILD_TESTS OFF CACHE BOOL "")
set(QT_BUILD_BENCHMARKS OFF CACHE BOOL "")
set(QT_BUILD_TOOLS_WHEN_CROSSCOMPILING OFF CACHE BOOL "")
set(QT_GENERATE_SBOM OFF CACHE BOOL "")
set(QT_QPA_DEFAULT_PLATFORM paguro CACHE STRING "")
set(QT_QPA_PLATFORMS paguro CACHE STRING "")
set(INPUT_openssl no CACHE STRING "")
set(INPUT_opengl no CACHE STRING "")

macro(crab_qt_features value)
  foreach(f ${ARGN})
    set(FEATURE_${f} ${value} CACHE BOOL "")
  endforeach()
endmacro()

# Modules.
crab_qt_features(OFF
  widgets dbus sql network xml concurrent printsupport testlib
  opengl opengles2 opengles3 opengles31 opengles32 egl vulkan
)

# Core: one thread, no processes, no dynamic loading, no system services.
crab_qt_features(OFF
  thread process processenvironment library dlopen sharedmemory
  systemsemaphore filesystemwatcher inotify eventfd forkfd_pidfd
  glib icu iconv journald syslog slog2 backtrace
  permissions settings lttng etw ctf
  std_atomic64
  relocatable reduce_relocations ltcg stack_protector
  pkg_config largefile zstd
  sessionmanager
)

# Gui: raster only, bundled image/font libraries, no platform services.
crab_qt_features(OFF
  xcb xlib xkbcommon xkbcommon_x11 wayland
  eglfs linuxfb directfb vnc evdev libinput tslib mtdev libudev
  fontconfig system_freetype system_harfbuzz system_png system_jpeg
  system_zlib system_pcre2 system_doubleconversion system_textmarkdownreader
  jpeg gif ico
  clipboard draganddrop desktopservices systemtrayicon
  sessionmanager tuiotouch kms gbm
)
crab_qt_features(ON
  gui freetype harfbuzz png
)

# Qml / Quick: bytecode interpreter only, no debugging services, no
# network access, no worker threads, software scene graph.
crab_qt_features(OFF
  qml_jit qml_debug qml_profiler qml_preview qml_network qml_worker_script
  qml_xml_http_request qml_xmllistmodel qml_ssl
  quick_designer quick_particles quick_shadereffect
  quickcontrols2_fusion quickcontrols2_imagine quickcontrols2_material
  quickcontrols2_universal quickcontrols2_macos quickcontrols2_ios
  quickcontrols2_windows quickcontrols2_fluentwinui3
  quick_sprite quick_canvas quick_path quick_shapes_designhelpers
  qml_animation_designer
)

# Size (docs/QT.md, "Size"): everything below is unused by the boot
# screens. The largest items: localized time-zone names (~3.8 MiB of
# tables; QML dates use local time, which here is UTC), accessibility,
# the PDF writer, rich text and the document formats. PCRE2 stays: Qt
# requires it.
crab_qt_features(OFF
  timezone timezone_locale hijricalendar islamiccivilcalendar jalalicalendar
  accessibility pdf picture movie
  textmarkdownreader textmarkdownwriter textodfwriter
  mimetype mimetype_database
  concatenatetablesproxymodel identityproxymodel sortfilterproxymodel
  transposeproxymodel stringlistmodel standarditemmodel rangemodel
  filesystemmodel
  undocommand undogroup undostack whatsthis tabletevent gestures action
  validator im
  imageformat_bmp imageformat_jpeg imageformat_ppm imageformat_xbm
  imageformat_xpm image_heuristic_mask image_text imageio_text_loading
  emojisegmenter trivial_auto_var_init_pattern libcpp_hardening future
)
crab_qt_features(OFF
  qml_designsupport qml_labs qml_locale
  qml_sfpm_model qml_list_model
  quick_animatedimage quick_dialogs quick_flipable quick_gridview
  quick_tableview quick_treeview quick_draganddrop
)
