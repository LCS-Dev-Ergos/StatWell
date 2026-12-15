PROFILE ?= debug
export PROFILE

.PHONY: build configure test check

build: configure
	cmake --build --preset "$$PROFILE"

configure:
	cmake --preset "$$PROFILE"

test: build
	ctest --preset "$$PROFILE"

# Match CI regardless of the selected build profile.
check:
	./scripts/check
