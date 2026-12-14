#pragma once

#include <iosfwd>

namespace statwell::cli {
void write_usage(std::ostream &out);
int run_sample_cli(int argc, char **argv);
} // namespace statwell::cli
