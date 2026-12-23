# SPDX-License-Identifier: GPL-2.0
#
# The Qt side of crab-boot (docs/QT.md): the "paguro" platform plugin and
# the QML boot menu, built against the Qt from qt/build.sh. Both are
# static libraries, so the linker script can keep their data cacheable
# apart from crab-boot's own (src/core/linker-qt.ld).

find_package(Qt6 ${CRAB_QT_VERSION} REQUIRED COMPONENTS Core Gui Qml Quick FbSupportPrivate)
qt_policy(SET QTP0001 NEW)
qt_policy(SET QTP0004 NEW)
set(CMAKE_AUTOMOC ON)

# Environment of ordinary C++ on picolibc/libc++ (qt/toolchain-paguro.cmake).
set(_crab_qt_env ${CRAB_QT_ENV_FLAGS})
separate_arguments(_crab_qt_env)

qt_add_plugin(crab-qpa STATIC
  CLASS_NAME QPaguroIntegrationPlugin
  PLUGIN_TYPE platforms
  platform/qpaguro.cpp
  platform/qpaguro.h
)
target_include_directories(crab-qpa PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} platform)
target_compile_options(crab-qpa PRIVATE ${_crab_qt_env})
target_compile_definitions(crab-qpa PRIVATE crabUiScale="${CRAB_UI_SCALE}")
target_link_libraries(crab-qpa PUBLIC Qt6::Core Qt6::Gui Qt6::GuiPrivate
  Qt6::FbSupportPrivate)

qt_add_library(crab-ui STATIC ui/crabui.cpp ui/bootbackend.h ui/logmodel.cpp
  ui/logmodel.h)
target_compile_options(crab-ui PRIVATE ${_crab_qt_env})
target_include_directories(crab-ui PRIVATE ui)
target_link_libraries(crab-ui PRIVATE crab-qpa Qt6::Core Qt6::Gui Qt6::Qml
  Qt6::Quick Qt6::qtquick2plugin Qt6::qmlplugin)

set(_crab_qml Main BootScreen BootProgressBar BootMenu EntryTile PillButton
  LoadingScreen LogView)
list(TRANSFORM _crab_qml PREPEND ui/ OUTPUT_VARIABLE _crab_qml_files)
list(TRANSFORM _crab_qml_files APPEND .qml)
foreach(qml ${_crab_qml})
  set_source_files_properties(ui/${qml}.qml PROPERTIES QT_RESOURCE_ALIAS ${qml}.qml)
endforeach()
qt_add_qml_module(crab-ui
  URI Paguro
  VERSION 1.0
  NO_PLUGIN
  QML_FILES ${_crab_qml_files}
)

# Images, under :/paguro.
qt_add_resources(crab-ui crab-assets
  PREFIX /paguro
  BASE ${PROJECT_SOURCE_DIR}/assets
  FILES
    ${PROJECT_SOURCE_DIR}/assets/paguro-logo.png
    ${PROJECT_SOURCE_DIR}/assets/icons/linux.png
    ${PROJECT_SOURCE_DIR}/assets/icons/macos.png
    ${PROJECT_SOURCE_DIR}/assets/icons/power.png
)

# Fonts, under :/paguro/fonts. Cut down to the characters the screens and
# the boot log can show (Latin-1, Latin Extended-A for partition and entry
# names, punctuation, arrows; box drawing in the log) with fonttools'
# pyftsubset, which qt/build.sh installs next to meson: ~1.1 MiB less.
# Without it the full fonts go in.
set(_crab_fonts FiraSans-Regular FiraSans-Medium FiraCode-Regular)
set(_crab_unicodes "U+0020-007E,U+00A0-017F,U+2010-2027,U+2030-203A,U+20AC,U+2122,U+2190-2195,U+2212,U+FFFD")
find_program(CRAB_PYFTSUBSET pyftsubset HINTS ${CRAB_QT_SYSROOT}/../venv/bin)
set(_crab_font_files "")
foreach(font ${_crab_fonts})
  set(_in ${PROJECT_SOURCE_DIR}/assets/fonts/${font}.ttf)
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/fonts/${font}.ttf)
  if(CRAB_PYFTSUBSET)
    set(_unicodes ${_crab_unicodes})
    set(_extra "")
    if(font MATCHES "^FiraCode")
      # The log turns ligatures off (LogView.qml): no layout features.
      string(APPEND _unicodes ",U+2500-257F")
      set(_extra --layout-features=)
    endif()
    add_custom_command(OUTPUT ${_out}
      COMMAND ${CRAB_PYFTSUBSET} ${_in} --unicodes=${_unicodes} ${_extra}
              --output-file=${_out}
      DEPENDS ${_in}
      COMMENT "Subsetting ${font}"
      VERBATIM)
  else()
    configure_file(${_in} ${_out} COPYONLY)
  endif()
  list(APPEND _crab_font_files ${_out})
endforeach()
if(NOT CRAB_PYFTSUBSET)
  message(WARNING "pyftsubset not found: the full fonts go into the image")
endif()
qt_add_resources(crab-ui crab-fonts
  PREFIX /paguro
  BASE ${CMAKE_CURRENT_BINARY_DIR}
  FILES ${_crab_font_files}
)
