# A single selection prevents incompatible runtimes from sharing a binary.
set(STATWELL_SANITIZER "none" CACHE STRING "Sanitizer instrumentation for StatWell targets")
set_property(CACHE STATWELL_SANITIZER PROPERTY STRINGS none asan-ubsan tsan)

if(STATWELL_SANITIZER STREQUAL "none")
  return()
elseif(STATWELL_SANITIZER STREQUAL "asan-ubsan")
  set(statwell_sanitize_flag "-fsanitize=address,undefined")
elseif(STATWELL_SANITIZER STREQUAL "tsan")
  set(statwell_sanitize_flag "-fsanitize=thread")
else()
  message(FATAL_ERROR "STATWELL_SANITIZER must be none, asan-ubsan or tsan")
endif()

# Some compiler drivers accept sanitizer flags without enabling instrumentation.
block()
  include(CheckCXXSourceCompiles)
  set(CMAKE_REQUIRED_FLAGS "${statwell_sanitize_flag}")
  if(STATWELL_SANITIZER STREQUAL "asan-ubsan")
    set(result STATWELL_HAS_ASAN_UBSAN)
    set(check [[
      #if !defined(__SANITIZE_ADDRESS__) && !__has_feature(address_sanitizer)
      #error AddressSanitizer is inactive
      #endif
      #if defined(__clang__) && !__has_feature(undefined_behavior_sanitizer)
      #error UndefinedBehaviorSanitizer is inactive
      #endif
    ]])
  else()
    set(result STATWELL_HAS_TSAN)
    set(check [[
      #if !defined(__SANITIZE_THREAD__) && !__has_feature(thread_sanitizer)
      #error ThreadSanitizer is inactive
      #endif
    ]])
  endif()
  check_cxx_source_compiles("
    #ifndef __has_feature
    #define __has_feature(feature) 0
    #endif
    ${check}
    int main() { return 0; }
  " ${result})
  if(NOT ${result})
    message(FATAL_ERROR "Cannot enable and link ${STATWELL_SANITIZER} with this toolchain")
  endif()
endblock()
