# Builds all PSP modules and test modules. Needs the pspdev toolchain in PATH.
#   make          build everything
#   make stage    copy the .prx files to ../build/ (served as host0:/ by usbhostfs_pc, DOC-65)
#   make clean
#   make CTL=0    release build: B-k has no restart commands (DOC-10 section 10)
MODULES = link usbnet shim agent runner cp
CTL ?= 1
TESTS = $(wildcard tests/cap_*)
STAGE = ../build

.PHONY: all clean stage $(MODULES) $(TESTS)

all: $(MODULES) $(TESTS)

link:
	$(MAKE) -C link CTL=$(CTL) CTL_FLAGS="$(CTL_FLAGS)"

usbnet: link
	$(MAKE) -C usbnet

shim: link
	$(MAKE) -C shim

agent:
	$(MAKE) -C agent

runner:
	$(MAKE) -C runner

cp:
	$(MAKE) -C cp

$(TESTS):
	$(MAKE) -C $@

stage: all
	mkdir -p $(STAGE)/psp $(STAGE)/tests
	cp link/usbnet_link.prx usbnet/usbnet.prx shim/usbnet_shim.prx shim/stub/usbnet_stub.prx agent/pnou_agent.prx cp/pnou_cp.prx $(STAGE)/psp/
	for t in $(TESTS); do cp $$t/$$(basename $$t).prx $(STAGE)/tests/; done
	mkdir -p $(STAGE)/psp/PNOURUN
	cp runner/EBOOT.PBP $(STAGE)/psp/PNOURUN/

clean:
	for d in $(MODULES) $(TESTS); do $(MAKE) -C $$d clean; done
