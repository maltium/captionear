set(_warnings -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion -Wno-missing-field-initializers)

add_library(captionear_core STATIC
  audio_buffer.cpp caption_session.cpp captioner.cpp models.cpp pipewire_capture.cpp segmenter.cpp steadier.cpp text.cpp translation_engine.cpp translator.cpp
  whisper_engine.cpp)
target_include_directories(captionear_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(captionear_core PUBLIC Threads::Threads PRIVATE whisper llama PkgConfig::PIPEWIRE)
target_compile_options(captionear_core PRIVATE ${_warnings})
target_compile_definitions(captionear_core PUBLIC APP_NAME="${APP_NAME}" APP_VERSION="${PROJECT_VERSION}")
if(NOT CAPTIONEAR_PORTABLE)
  target_compile_definitions(captionear_core PRIVATE CAPTIONEAR_MODEL_DIR="${CMAKE_SOURCE_DIR}/models")
endif()
if(CAPTIONEAR_SANITIZE)
  target_compile_options(captionear_core PUBLIC -fsanitize=${CAPTIONEAR_SANITIZE} -fno-omit-frame-pointer -g)
  target_link_options(captionear_core PUBLIC -fsanitize=${CAPTIONEAR_SANITIZE})
endif()

add_executable(captionear-cli main_cli.cpp)
target_link_libraries(captionear-cli PRIVATE captionear_core)
target_compile_options(captionear-cli PRIVATE ${_warnings})

if(CAPTIONEAR_GUI)
  add_executable(captionear
    ui/about.cpp ui/app.cpp ui/autostart.cpp ui/backdrop.cpp ui/icons.cpp ui/main.cpp ui/model_downloader.cpp ui/models_window.cpp
    ui/overlay.cpp ui/settings.cpp ui/transcript_view.cpp ui/translations.cpp ui/x11.cpp
    ${CMAKE_SOURCE_DIR}/icons/icons.qrc ${CMAKE_SOURCE_DIR}/licences/licences.qrc)
  set_target_properties(captionear PROPERTIES AUTOMOC ON AUTORCC ON)

  # Every translations/captionear_<language>.ts becomes part of the program.
  file(GLOB _translations CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/translations/captionear_*.ts)
  foreach(_ts ${_translations})
    get_filename_component(_name ${_ts} NAME_WE)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${_name}.qm
                       COMMAND ${LRELEASE} -silent ${_ts} -qm ${CMAKE_CURRENT_BINARY_DIR}/${_name}.qm DEPENDS ${_ts})
    list(APPEND _compiled ${CMAKE_CURRENT_BINARY_DIR}/${_name}.qm)
  endforeach()
  qt_add_resources(captionear translations PREFIX /i18n BASE ${CMAKE_CURRENT_BINARY_DIR} FILES ${_compiled})

  # Brings the translation files up to date with the texts in the source code.
  set(_lupdate ${LUPDATE} -silent -locations none -tr-function-alias QT_TRANSLATE_NOOP+=TRANSLATABLE
      -extensions cpp,hpp ${CMAKE_SOURCE_DIR}/src)
  set(_folder ${CMAKE_SOURCE_DIR}/translations)
  set(_others ${_translations})
  list(REMOVE_ITEM _others ${_folder}/captionear_en.ts)
  if(_others)
    set(_update_others COMMAND ${_lupdate} -ts ${_others})
  endif()
  add_custom_target(update_translations
    COMMAND ${_lupdate} -no-obsolete -source-language en -ts ${_folder}/template.ts
    COMMAND ${_lupdate} -no-obsolete -pluralonly -source-language en -target-language en -ts ${_folder}/captionear_en.ts
    ${_update_others}
    VERBATIM)
  target_link_libraries(captionear PRIVATE captionear_core Qt6::Widgets Qt6::Network X11::X11 X11::Xcomposite X11::Xfixes)
  target_compile_options(captionear PRIVATE ${_warnings})
  target_compile_definitions(captionear PRIVATE QT_NO_CAST_TO_ASCII QT_NO_KEYWORDS)
endif()
