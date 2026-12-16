# ================================================================================= #
# ----------------------------- Makefile for StatWell ----------------------------- #
# ================================================================================= #
#
# CMake presets own the build directory, compiler settings and sanitizer flags.
# Run make help for the available shortcuts.

PROFILE ?= debug
ARGS ?= --metric load
export PROFILE ARGS

.DEFAULT_GOAL := build
.PHONY: build configure compdb test run format format-check tidy check nix-build clean help

configure:
	cmake --preset "$$PROFILE"

compdb: configure
	@test -f "builds/$$PROFILE/compile_commands.json"
	@if test -e compile_commands.json && ! test -L compile_commands.json; then \
		echo 'Refusing to replace an existing compile_commands.json' >&2; exit 1; \
	fi
	ln -sfn "builds/$$PROFILE/compile_commands.json" compile_commands.json

build: configure
	cmake --build --preset "$$PROFILE"

test: build
	ctest --preset "$$PROFILE"

run: build
	@python3 -c 'import os, shlex; os.execv("builds/" + os.environ["PROFILE"] + "/statwell", ["statwell", "sample", *shlex.split(os.environ["ARGS"])])'

format format-check:
	./scripts/check $@

tidy: build
	./scripts/check tidy "$$PROFILE"

# Match CI regardless of the selected build profile.
check:
	./scripts/check

nix-build:
	nix build .#statwell --no-link

clean:
	cmake --build --preset "$$PROFILE" --target clean

help:
	@echo 'make [configure|compdb|build|test|run|format|format-check|tidy|check|nix-build|clean]'
	@echo 'PROFILE=debug|release|relwithdebinfo|asan-ubsan|tsan (default debug)'
	@echo 'make run ARGS="--metric load" runs a sample. make check always uses Debug.'
	@echo 'compdb links the selected compilation database. clean removes its build outputs.'
