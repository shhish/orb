SWIFTC ?= swiftc
ARCH ?= $(shell uname -m)

build/orb-speechd: main.swift Makefile
	mkdir -p build
	$(SWIFTC) -O -parse-as-library -swift-version 6 -target $(ARCH)-apple-macosx26.0 \
		-module-cache-path build/module-cache -o $@ main.swift
