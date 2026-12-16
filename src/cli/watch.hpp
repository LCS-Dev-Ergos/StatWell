//===------------------------------------------------------------------------------------------===//
/**
 * @file src/cli/watch.hpp
 * @brief Declares the foreground SketchyBar watch command.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

namespace statwell::cli {
/// Borrow argv (including the executable and watch subcommand) for the foreground watch.
/// Return 0 for help, 1 if help cannot be written, or 2 for invalid arguments, a relative
/// runtime directory or unsupported platforms. On macOS a valid watch retries delivery and
/// cache reads until terminated and never starts a publisher.
int run_watch_command(int argc, char** argv);
} // namespace statwell::cli
