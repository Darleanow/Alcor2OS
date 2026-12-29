# Optional host tools for installations without system-wide CI dependencies.
CHECK_PREFIX ?= $(CURDIR)/thirdparty/check-tools
ifneq ($(wildcard $(CHECK_PREFIX)/bin),)
check: export PATH := $(CHECK_PREFIX)/bin:$(PATH)
check: export C_INCLUDE_PATH := $(CHECK_PREFIX)/include$(if $(C_INCLUDE_PATH),:$(C_INCLUDE_PATH))
check: export LIBRARY_PATH := $(CHECK_PREFIX)/lib/native$(if $(LIBRARY_PATH),:$(LIBRARY_PATH))
check: export LD_LIBRARY_PATH := $(CHECK_PREFIX)/lib/native$(if $(LD_LIBRARY_PATH),:$(LD_LIBRARY_PATH))
check: export PERL5LIB := $(CHECK_PREFIX)/share/perl5:$(CHECK_PREFIX)/lib/perl5$(if $(PERL5LIB),:$(PERL5LIB))
check: export GVBINDIR := $(CHECK_PREFIX)/lib/graphviz
endif

# Keep stages ordered even under make -j. Neither disk.img nor the full ISO
# is needed for the kernel-only boot image.
.PHONY: check
check:
	@for tool in clang-format-21 clang-tidy cppcheck clang ld.lld nasm xorriso genhtml dot doxygen; do \
		command -v "$$tool" >/dev/null || { echo "make check requires $$tool" >&2; exit 1; }; \
	done
	$(MAKE) format-check
	$(MAKE) musl
	$(MAKE) qa
	$(MAKE) iso-kernel BUILD=build/check CC=clang LD=ld.lld
	$(MAKE) musl-cross freetype harfbuzz ncurses
	$(MAKE) user
	$(MAKE) -C user/apps/fleed test
	$(MAKE) -B coverage
	doxygen docs/Doxyfile
	@echo "Local checks passed."
