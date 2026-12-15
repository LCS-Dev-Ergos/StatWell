# Compile and link against the selected standard library without running target code.
block()
  try_compile(STATWELL_HAS_REQUIRED_LIBRARY
    SOURCE_FROM_CONTENT requirements.cpp [[
      #include <expected>
      #include <stop_token>
      #include <thread>

      int main() {
        std::jthread worker([](std::stop_token) {});
        worker.request_stop();
        auto result = std::expected<int, int>{0}
            .and_then([](int n) { return std::expected<int, int>{n}; })
            .transform([](int n) { return n; });
        return *result;
      }
    ]]
    NO_CACHE
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    LINK_LIBRARIES Threads::Threads
    OUTPUT_VARIABLE STATWELL_LIBRARY_LOG)
  if(NOT STATWELL_HAS_REQUIRED_LIBRARY)
    message(FATAL_ERROR
      "StatWell requires C++23 with std::expected::and_then, std::expected::transform, "
      "std::jthread and std::stop_token. Check the compiler and standard library.\n"
      "${STATWELL_LIBRARY_LOG}")
  endif()
endblock()
