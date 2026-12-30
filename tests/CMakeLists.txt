add_executable(unit_tests unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE captionear_core)
add_test(NAME unit COMMAND unit_tests)

if(CAPTIONEAR_GUI)
  add_executable(downloader_tests downloader_tests.cpp ${CMAKE_SOURCE_DIR}/src/ui/model_downloader.cpp)
  set_target_properties(downloader_tests PROPERTIES AUTOMOC ON)
  target_include_directories(downloader_tests PRIVATE ${CMAKE_SOURCE_DIR}/src/ui)
  target_link_libraries(downloader_tests PRIVATE captionear_core Qt6::Core Qt6::Network)
  add_test(NAME downloader COMMAND downloader_tests)

  add_executable(settings_tests settings_tests.cpp ${CMAKE_SOURCE_DIR}/src/ui/settings.cpp)
  target_include_directories(settings_tests PRIVATE ${CMAKE_SOURCE_DIR}/src/ui)
  target_link_libraries(settings_tests PRIVATE captionear_core Qt6::Gui)
  add_test(NAME settings COMMAND settings_tests)
endif()

if(WIN32)
  add_executable(play_wav play_wav.cpp)  # for capture.ps1
  target_link_libraries(play_wav PRIVATE captionear_core ole32)
endif()
