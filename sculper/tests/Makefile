# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Standalone build for the Sculper core tests. It exists so the CI can verify the core
# logic with nothing but a C++20 compiler, before (and independently of) the full CMake
# build that needs the upstream Blender tree.

CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion
CORE      = ../core
BUILD     = build

.PHONY: all test sim clean

all: test sim

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_quality_governor: test_quality_governor.cc $(CORE)/quality_governor.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_quality_governor.cc $(CORE)/quality_governor.cc

$(BUILD)/governor_sim: governor_sim.cc $(CORE)/quality_governor.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ governor_sim.cc $(CORE)/quality_governor.cc

test: $(BUILD)/test_quality_governor
	./$(BUILD)/test_quality_governor

sim: $(BUILD)/governor_sim
	./$(BUILD)/governor_sim

clean:
	rm -rf $(BUILD)
