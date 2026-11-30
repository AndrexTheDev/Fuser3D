# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Standalone build for the Sculper core tests. It exists so the CI can verify the core
# logic with nothing but a C++20 compiler, before (and independently of) the full CMake
# build that needs the upstream Blender tree.

CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion
CORE      = ../core
INCLUDE   = ../../include
BUILD     = build

.PHONY: all test sim core clean

all: test sim core

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_quality_governor: test_quality_governor.cc $(CORE)/quality_governor.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_quality_governor.cc $(CORE)/quality_governor.cc

# The theme table is generated (tools/theme/map_btheme.py); compiling it here proves the
# generator emits valid C++, not just valid-looking text.
$(BUILD)/test_btheme_assignments: test_btheme_assignments.cc $(INCLUDE)/sculper/btheme_assignments.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -I$(INCLUDE) -o $@ test_btheme_assignments.cc

$(BUILD)/governor_sim: governor_sim.cc $(CORE)/quality_governor.cc | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ governor_sim.cc $(CORE)/quality_governor.cc

test: $(BUILD)/test_quality_governor $(BUILD)/test_btheme_assignments
	./$(BUILD)/test_quality_governor
	./$(BUILD)/test_btheme_assignments

sim: $(BUILD)/governor_sim
	./$(BUILD)/governor_sim

clean:
	rm -rf $(BUILD)
