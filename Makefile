# rcsolver — C++17 RC line phase-scan solver + CLI + HTTP service.
# No third-party dependencies.  Works with g++ (Debian/Ubuntu) or clang++.

CXX      ?= g++
AR       ?= ar
RM       ?= rm -f

PREFIX   ?= /usr/local
BINDIR   := $(PREFIX)/bin
INCDIR   := $(PREFIX)/include/rcsolver
LIBDIR   := $(PREFIX)/lib

BUILD    := build
INCLUDES := -Iinclude -Isrc
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -pthread $(INCLUDES)
LDFLAGS  ?= -pthread

# STATIC=1 produces fully static release binaries (used by the Docker image).
ifeq ($(STATIC),1)
  LDFLAGS += -static
endif

CORE_OBJ := $(BUILD)/rcsolver.o
CLI_OBJ  := $(BUILD)/rcscan_cli.o
SRV_OBJ  := $(BUILD)/rcserve.o

LIB_A    := $(BUILD)/librcsolver.a
LIB_SO   := $(BUILD)/librcsolver.so
CLI_BIN  := $(BUILD)/rcscan
SRV_BIN  := $(BUILD)/rcserve

.PHONY: all lib binaries test selftest rss clean install docker-build

all: lib binaries

lib: $(LIB_A) $(LIB_SO)

binaries: $(CLI_BIN) $(SRV_BIN)

$(BUILD):
	mkdir -p $(BUILD)

$(CORE_OBJ): src/rcsolver.cpp include/rcsolver/rcsolver.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -c $< -o $@

$(CLI_OBJ): src/rcscan_cli.cpp src/rcapi.h src/minijson.h include/rcsolver/rcsolver.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(SRV_OBJ): src/rcserve.cpp src/rcapi.h src/minijson.h include/rcsolver/rcsolver.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(LIB_A): $(CORE_OBJ)
	$(AR) rcs $@ $^

$(LIB_SO): $(CORE_OBJ)
	$(CXX) -shared -fPIC -Wl,-soname,librcsolver.so.1 -o $@ $^

$(CLI_BIN): $(CLI_OBJ) $(LIB_A)
	$(CXX) $(CXXFLAGS) $< $(LIB_A) $(LDFLAGS) -o $@

$(SRV_BIN): $(SRV_OBJ) $(LIB_A)
	$(CXX) $(CXXFLAGS) $< $(LIB_A) $(LDFLAGS) -o $@

selftest: $(CLI_BIN)
	$(CLI_BIN) selftest

rss: $(CLI_BIN)
	$(CLI_BIN) stress --n 65536

test: all
	bash tests/run_tests.sh

clean:
	$(RM) -rf $(BUILD)

install: all
	install -d $(BINDIR) $(INCDIR) $(LIBDIR)
	install -m 0755 $(CLI_BIN) $(SRV_BIN) $(BINDIR)/
	install -m 0644 include/rcsolver/rcsolver.h $(INCDIR)/rcsolver.h
	install -m 0644 $(LIB_A) $(LIBDIR)/librcsolver.a
	install -m 0755 $(LIB_SO) $(LIBDIR)/librcsolver.so.1.0.0
	ln -sf librcsolver.so.1.0.0 $(LIBDIR)/librcsolver.so.1
	ln -sf librcsolver.so.1.0.0 $(LIBDIR)/librcsolver.so
	ldconfig 2>/dev/null || true

docker-build:
	docker compose build
