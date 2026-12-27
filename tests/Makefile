# Host tests of the Fibernet firmware's hardware independent logic.
#
#   wsl make -C tests          (from any Windows shell, in the repository root)
#   make -C tests              (on Linux)
#
# Needs gcc with AddressSanitizer and make, nothing else. The real firmware files are compiled and linked with the
# stubs in stubs/ (FreeRTOS, sockets, SD card, UART, PIC32 registers). Single area: make -C tests min
#
# Tests marked XFAIL show a known bug of the firmware. They are expected to fail; one that starts to pass is reported
# as an error, so that the mark gets removed (XFAIL(...) -> TEST(...)) together with the fix.

# ---- where the firmware files are: the only part to adapt when files move ----
# (Pic32FastSd/include stays out, as in the firmware project: its older diskio.h would hide the one of RtosFs, depending on
# the order in which make lists the folders, which is sorted from make 4.3 on)
FW_DIRS  := .. ../THex ../ModulesGlue ../apps ../Modules/TTerm/Core ../Modules/Pic32FastSd
FW_INC   := .. ../include ../THex/include ../apps ../FreeRTOS/Core/include \
            ../FreeRTOS/TCPIP/include ../FreeRTOS/TCPIP/portable/Compiler/GCC \
            $(filter-out ../Modules/Pic32FastSd/include,$(wildcard ../Modules/*/include)) ../Modules/TTerm/Core/include ../Modules/TTerm/apps/include

# firmware files linked into every area; what a test doesn't reach is dropped by the linker (--gc-sections)
FW       := min FiberComms FiberTerm UdpLink NetConfig UD3 Bootfile startup Board ini THex System FTP FTP_commands FS Boot communication_api cybtldr_api cybtldr_command cybtldr_parse \
            utilH_build TTerm TTerm_AC TTerm_cmd TTerm_cwd
# test_min.c brings its own handlers instead of FiberComms.c
FW_min   := min
# test_ftp.c records what FTP.c calls in FiberComms.c and Boot.c
FW_ftp   := $(filter-out min FiberComms FiberTerm UdpLink Boot startup,$(FW))

# test_sd.c runs the real SD card driver against a card that is simulated at the SPI bytes, with the FS task on top
FW_sd    := mmcpic32 FS

AREAS := $(patsubst test_%.c,%,$(wildcard test_*.c))

# Fixes of library bugs in the submodules. The tests that show such a bug (XFAIL_TTERM, XFAIL_UTILH in framework/test.h)
# are expected to fail with a library version from before the fixes and have to pass with them.
# Which one it is, is read from the library's source; "make TTERM_FIXED=0" (or 1) overrides it.
TTERM_FIXED ?= $(shell grep -q 'return TERM_ARGS_ERROR_STRING_LITERAL' ../Modules/TTerm/Core/TTerm.c && echo 1 || echo 0)
UTILH_FIXED ?= $(shell grep -q 'f_gets returns its buffer' ../Modules/utilH/util.c && echo 1 || echo 0)
FASTSD_FIXED ?= $(shell grep -q 'card_recover' ../Modules/Pic32FastSd/mmcpic32.c && echo 1 || echo 0)
# ------------------------------------------------------------------------------

CC       := gcc
BUILD    := build
# -no-pie keeps the test heap below 4 GB: the firmware casts pointers to uint32_t
FLAGS    := -std=gnu11 -g -O1 -fno-omit-frame-pointer -fcommon -no-pie -fno-pie -fsanitize=address \
            -ffunction-sections -fdata-sections -DTTERM_FIXED=$(TTERM_FIXED) -DUTILH_FIXED=$(UTILH_FIXED) -DFASTSD_FIXED=$(FASTSD_FIXED)
INC      := -Istubs -Iframework $(addprefix -I,$(FW_INC))
FWFLAGS  := $(FLAGS) $(INC) -include ../include/xc32_compat.h -w
TFLAGS   := $(FLAGS) $(INC) -include ../include/xc32_compat.h -Wall -Wno-unused-function -Wno-pointer-sign \
            -Wno-comment -Wno-format -Wno-unknown-pragmas
STUBS    := $(patsubst stubs/%.c,$(BUILD)/stubs/%.o,$(wildcard stubs/*.c))
HEADERS  := $(wildcard stubs/*.h stubs/sys/*.h framework/*.h) Makefile

vpath %.c $(FW_DIRS)

# FORCE has to be phony: with .SECONDARY a prerequisite that is no file is treated as an intermediate file, and its
# absence doesn't rebuild anything (the firmware objects were only rebuilt when their own .c file had changed, not
# when a header or a file they include had)
.PHONY: all clean FORCE $(AREAS)
.SECONDARY:

all: $(addprefix $(BUILD)/test_,$(AREAS))
	@echo "libraries: TTerm $(if $(filter 1,$(TTERM_FIXED)),with the fixes,without the fixes), utilH $(if $(filter 1,$(UTILH_FIXED)),with the fixes,without the fixes), Pic32FastSd $(if $(filter 1,$(FASTSD_FIXED)),with the fixes,without the fixes)"
	@fail=0; for t in $^; do ./$$t || fail=1; done; \
	 if [ $$fail = 0 ]; then echo "ALL AREAS PASSED"; else echo "THERE ARE FAILURES"; exit 1; fi

$(AREAS): %: $(BUILD)/test_%
	@./$<

define AREA_RULE
$(BUILD)/test_$(1): $(BUILD)/test_$(1).o $(BUILD)/framework/test.o $(STUBS) $(patsubst %,$(BUILD)/fw/%.o,$(or $(FW_$(1)),$(FW)))
	@$(CC) $(FLAGS) -Wl,--gc-sections $$^ -lm -o $$@
endef
$(foreach a,$(AREAS),$(eval $(call AREA_RULE,$(a))))

# always rebuilt from the firmware source: no header dependencies are tracked for it
$(BUILD)/fw/%.o: %.c FORCE
	@mkdir -p $(@D)
	@$(CC) $(FWFLAGS) -c $< -o $@
FORCE:

$(BUILD)/stubs/%.o: stubs/%.c $(HEADERS) FORCE
	@mkdir -p $(@D)
	@$(CC) $(TFLAGS) -c $< -o $@

$(BUILD)/framework/%.o: framework/%.c $(HEADERS)
	@mkdir -p $(@D)
	@$(CC) $(TFLAGS) -c $< -o $@

$(BUILD)/test_%.o: test_%.c $(HEADERS) FORCE
	@mkdir -p $(@D)
	@$(CC) $(TFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD)
