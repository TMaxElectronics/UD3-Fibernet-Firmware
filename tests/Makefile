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
FW_DIRS  := .. ../THex ../ModulesGlue ../apps ../Modules/TTerm/Core
FW_INC   := .. ../include ../THex/include ../apps ../FreeRTOS/Core/include \
            ../FreeRTOS/TCPIP/include ../FreeRTOS/TCPIP/portable/Compiler/GCC \
            $(wildcard ../Modules/*/include) ../Modules/TTerm/Core/include ../Modules/TTerm/apps/include

# firmware files linked into every area; what a test doesn't reach is dropped by the linker (--gc-sections)
FW       := min FiberComms FiberTerm UdpLink NetConfig UD3 Bootfile startup Board ini THex System FTP FTP_commands FS Boot communication_api cybtldr_api cybtldr_command cybtldr_parse \
            utilH_build TTerm TTerm_AC TTerm_cmd TTerm_cwd
# test_min.c brings its own handlers instead of FiberComms.c
FW_min   := min
# test_ftp.c records what FTP.c calls in FiberComms.c and Boot.c
FW_ftp   := $(filter-out min FiberComms FiberTerm UdpLink Boot startup,$(FW))

AREAS := $(patsubst test_%.c,%,$(wildcard test_*.c))
# ------------------------------------------------------------------------------

CC       := gcc
BUILD    := build
# -no-pie keeps the test heap below 4 GB: the firmware casts pointers to uint32_t
FLAGS    := -std=gnu11 -g -O1 -fno-omit-frame-pointer -fcommon -no-pie -fno-pie -fsanitize=address \
            -ffunction-sections -fdata-sections
INC      := -Istubs -Iframework $(addprefix -I,$(FW_INC))
FWFLAGS  := $(FLAGS) $(INC) -include ../include/xc32_compat.h -w
TFLAGS   := $(FLAGS) $(INC) -include ../include/xc32_compat.h -Wall -Wno-unused-function -Wno-pointer-sign \
            -Wno-comment -Wno-format -Wno-unknown-pragmas
STUBS    := $(patsubst stubs/%.c,$(BUILD)/stubs/%.o,$(wildcard stubs/*.c))
HEADERS  := $(wildcard stubs/*.h stubs/sys/*.h framework/*.h) Makefile

vpath %.c $(FW_DIRS)

.PHONY: all clean $(AREAS)
.SECONDARY:

all: $(addprefix $(BUILD)/test_,$(AREAS))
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
