# SPDX-License-Identifier: GPL-3.0-only
# PCG Windows workflow. Native compilation remains in CMake/Ninja.
.DEFAULT_GOAL := help
.NOTPARALLEL:

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
POWERSHELL ?= powershell.exe
BUILD_DIR ?= $(ROOT)/cmake-build-pcg
MSYS_ROOT ?= C:/msys64
JOBS ?= 4
VERSION ?=
DEPENDENCY_CACHE ?=
PACKAGE ?=
SERVICE_ROOT ?=
TEST_FILTER ?= Input*:PcgControllerFeedback.*:Config*:CryptoTest.*:ClientAuthorizationTest.*:PairingHttpHandlerTest.*:ControlPacketTests.*:StreamControlTests.*:ConfiguredGamepads/VirtualHidInputTest.*

ifeq ($(OS),Windows_NT)
SHELL := cmd.exe
.SHELLFLAGS := /D /C
pcg = "$(POWERSHELL)" -NoProfile -ExecutionPolicy Bypass -File "$(ROOT)/scripts/pcg/windows.ps1" -Action $(1) -BuildDirectory "$(BUILD_DIR)" -MsysRoot "$(MSYS_ROOT)" -Jobs $(JOBS) $(if $(VERSION),-Version "$(VERSION)",) $(if $(DEPENDENCY_CACHE),-DependencyCache "$(DEPENDENCY_CACHE)",) $(if $(PACKAGE),-Package "$(PACKAGE)",) $(if $(SERVICE_ROOT),-ServiceRoot "$(SERVICE_ROOT)",) -TestFilter "$(TEST_FILTER)"
else
pcg = $(error These PCG service targets require Windows; see docs/building.md for native CMake builds on other platforms)
endif

.PHONY: help doctor configure build test package install install-plan all

help:
	@echo Sunshine PCG - Windows build and existing-service update
	@echo   make doctor        - check MSYS2 UCRT64, Git and Node prerequisites
	@echo   make build         - configure and compile Sunshine plus web UI
	@echo   make test          - build and run controller and security regressions
	@echo   make package       - test and stage an immutable package with SHA256 manifest
	@echo   make install-plan  - prepare a package and inspect the service update
	@echo   make install       - prepare and install with Windows UAC
	@echo   make install PACKAGE=path - install a previously reviewed package
	@echo Options: VERSION=2026.1212.1 JOBS=4 BUILD_DIR=path MSYS_ROOT=C:/msys64
	@echo Details: docs/pcg-build.md

doctor:
	@$(call pcg,doctor)

configure:
	@$(call pcg,configure)

build: configure
	@$(call pcg,build)

test: build
	@$(call pcg,test)

package: test
	@$(call pcg,package)

all: package

ifeq ($(strip $(PACKAGE)),)
install install-plan: package
endif

install:
	@$(call pcg,install)

install-plan:
	@$(call pcg,install-plan)
