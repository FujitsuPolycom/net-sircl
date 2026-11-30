# net-sircl: an NCCL network plugin for DGX Spark cabling.
#
#   make                       libnccl-net-sircl.so against libibverbs (the plugin NCCL loads)
#   make emu                   libnccl-net-sircl-emu.so against the shared-memory verbs stand-in (tests/standin):
#                              NCCL drives it between processes of one host, for tests without a RoCE device
#   make check                 the CPU tests (tests/test_net_sircl.py): no NCCL, GPU, RoCE device or Spark
#   make install PREFIX=/usr/local   installs lib/libnccl-net-sircl.so and share/doc/net-sircl/
#
# Builds need a C11 compiler and, for the plugin, libibverbs headers (rdma-core). NCCL's plugin headers are
# vendored in nccl/ (see NOTICE); no NCCL tree is needed.

VERSION := $(shell cat VERSION)
CC ?= cc
PYTHON ?= python3
PREFIX ?= /usr/local
CFLAGS ?= -std=gnu11 -O2 -g -Wall -Wextra -Werror -pthread
VISIBILITY_FLAGS := -fvisibility=hidden
HARDEN_LDFLAGS := -Wl,-z,relro,-z,now
STANDIN := tests/standin
# The bundled core beside this directory comes first: a directory that merely happens to be called
# transport-core next to the checkout must not be compiled in instead. CORE=<path> selects another.
CORE ?= $(firstword $(wildcard ../transport-core ../../transport-core))
CORE_SOURCES := $(CORE)/src/core.c $(CORE)/src/topology.c $(CORE)/src/sysfs.c net_sircl_plan.c
CORE_HEADERS := $(wildcard $(CORE)/include/sircl_core/*.h)
CPPFLAGS += -I$(CORE)/include -include .core-build/core_identity.h

all: libnccl-net-sircl.so

libnccl-net-sircl.so: net_sircl.c net_sircl.h net_sircl.map net_sircl_profile.h $(wildcard nccl/*.h) VERSION $(CORE_SOURCES) $(CORE_HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(VISIBILITY_FLAGS) -fPIC -shared -DNET_SIRCL_RELEASE='"$(VERSION)"' -I. net_sircl.c $(CORE_SOURCES) \
	  -Wl,-soname,libnccl-net-sircl.so -Wl,--version-script=net_sircl.map $(HARDEN_LDFLAGS) -o $@ -libverbs

emu: libnccl-net-sircl-emu.so

libnccl-net-sircl-emu.so: net_sircl.c net_sircl.h net_sircl_profile.h $(wildcard nccl/*.h) $(STANDIN)/shm_verbs.c VERSION $(CORE_SOURCES) $(CORE_HEADERS) $(CORE)/src/shm_verbs.c $(CORE)/src/shm_memory.c $(CORE)/src/shm_memory.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(VISIBILITY_FLAGS) -fPIC -shared -DNET_SIRCL_RELEASE='"$(VERSION)"' -DNET_SIRCL_STANDIN -I. \
	  -I$(STANDIN)/fake_verbs -I$(STANDIN) net_sircl.c $(STANDIN)/shm_verbs.c $(CORE_SOURCES) \
	  -Wl,-soname,libnccl-net-sircl-emu.so $(HARDEN_LDFLAGS) -o $@

check:
	@test -n "$(CORE)" || { echo "transport-core is required beside net-sircl"; exit 1; }
	$(PYTHON) tests/test_net_sircl.py

install: libnccl-net-sircl.so
	install -D -m 0755 libnccl-net-sircl.so $(DESTDIR)$(PREFIX)/lib/libnccl-net-sircl.so
	install -D -m 0644 README.md $(DESTDIR)$(PREFIX)/share/doc/net-sircl/README.md
	install -D -m 0644 ROUTE-ALLOWANCE.md $(DESTDIR)$(PREFIX)/share/doc/net-sircl/ROUTE-ALLOWANCE.md
	install -D -m 0644 PROFILING.md $(DESTDIR)$(PREFIX)/share/doc/net-sircl/PROFILING.md
	install -D -m 0644 LICENSE $(DESTDIR)$(PREFIX)/share/doc/net-sircl/LICENSE
	install -D -m 0644 NOTICE $(DESTDIR)$(PREFIX)/share/doc/net-sircl/NOTICE
	install -D -m 0644 $(CORE)/NOTICE $(DESTDIR)$(PREFIX)/share/doc/net-sircl/TRANSPORT-CORE-NOTICE
	install -D -m 0644 $(CORE)/VERSION $(DESTDIR)$(PREFIX)/share/doc/net-sircl/TRANSPORT-CORE-VERSION
	install -D -m 0644 nccl/LICENSE.txt $(DESTDIR)$(PREFIX)/share/doc/net-sircl/NCCL-LICENSE.txt

clean:
	rm -rf libnccl-net-sircl.so libnccl-net-sircl-emu.so .core-build

.PHONY: all emu check install clean

# The source digest covers transport-core sources, headers and tools, not the compiled library.
.core-build/core_identity.h: $(wildcard $(CORE)/src/*.c $(CORE)/src/*.h) $(wildcard $(CORE)/include/*.h) $(wildcard $(CORE)/include/sircl_core/*) $(wildcard $(CORE)/tools/*.py) $(CORE)/VERSION
	$(PYTHON) $(CORE)/tools/identity.py --output $@
libnccl-net-sircl.so libnccl-net-sircl-emu.so: .core-build/core_identity.h net_sircl_compat.h net_sircl_plan.h net_sircl_tuner.h net_sircl_admission.h net_sircl_connection.h net_sircl_config.h

CPPFLAGS += -DSIRCL_CORE_STATIC
