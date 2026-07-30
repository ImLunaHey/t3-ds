#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifneq ($(filter test docker,$(MAKECMDGOALS)),)

.PHONY: test docker

test:
	$(MAKE) -C tests

docker:
	docker run --rm -v "$(CURDIR):/work" -w /work devkitpro/devkitarm:latest make

else

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM. For the container build, run: make docker")
endif

include $(DEVKITARM)/ds_rules

TARGET      := t3code-ds
BUILD       := build
SOURCES     := source
INCLUDES    := include

ARCH        := -march=armv5te -mtune=arm946e-s -mthumb
CFLAGS      := -g -Wall -Wextra -Werror -Os -ffunction-sections -fdata-sections $(ARCH)
CFLAGS      += $(INCLUDE) -DARM9
ifeq ($(UI_PREVIEW),1)
CFLAGS      += -DT3DS_UI_PREVIEW
endif
CXXFLAGS    := $(CFLAGS) -fno-rtti -fno-exceptions
ASFLAGS     := -g $(ARCH)
LDFLAGS     := -specs=ds_arm9.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)
LIBS        := -lfat -ldswifi9 -lnds9
LIBDIRS     := $(LIBNDS)

GAME_TITLE     := T3 Code DS
GAME_SUBTITLE1 := T3 Code client
GAME_SUBTITLE2 := imlunahey

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)

CFILES        := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES      := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES        := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))

ifeq ($(strip $(CPPFILES)),)
export LD := $(CC)
else
export LD := $(CXX)
endif

export OFILES   := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export INCLUDE  := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                   $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                   -I$(CURDIR)/$(BUILD)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: all clean $(BUILD)

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).elf $(TARGET).nds

else

$(OUTPUT).nds: $(OUTPUT).elf
$(OUTPUT).elf: $(OFILES)

-include $(DEPSDIR)/*.d

endif

endif
