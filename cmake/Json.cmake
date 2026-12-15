find_package(nlohmann_json 3.12.0 EXACT CONFIG QUIET)
if(NOT nlohmann_json_FOUND)
  include(FetchContent)
  FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
    SYSTEM)
  # Limit dependency options to the fetched project.
  block()
    set(JSON_BuildTests OFF)
    set(JSON_Install OFF)
    FetchContent_MakeAvailable(nlohmann_json)
  endblock()
endif()
