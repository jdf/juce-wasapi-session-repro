cmake_minimum_required(VERSION 3.25)
project(JuceWasapiSessionRepro VERSION 1.0.0)

include(FetchContent)
FetchContent_Declare(
  JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 9.0.1
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_console_app(SessionRepro PRODUCT_NAME "SessionRepro")
target_sources(SessionRepro PRIVATE main.cpp)
target_link_libraries(SessionRepro PRIVATE juce::juce_audio_devices)
