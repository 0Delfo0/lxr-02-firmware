# Host-side unit tests for the HAL-free codec, meter, FX and feedback FM. Uses the
# system C compiler.
#   make -C tests/host        build and run
#   make -C tests/host clean
ROOT    := ../..
CC      ?= cc

# __fp16 is an ARM type: Reverb.c and Freeze.c use it, so on a non-ARM host the
# tests did not compile at all and had to be skipped. _Float16 is the C23 type
# with the same IEEE binary16 storage format, and like __fp16 on Cortex-M7 it is
# computed by converting to float, so the results match. Defined only where the
# compiler does not already know __fp16.
FP16 := $(shell echo '__fp16 x;' | $(CC) -xc -c -o /dev/null - 2>/dev/null || echo -D__fp16=_Float16)

# The target has unsigned plain char (arm-none-eabi defines __CHAR_UNSIGNED__),
# x86 has signed. The firmware uses plain char for file names and FatFs paths,
# so the host build matches the target instead of the host.
CFLAGS  ?= -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
CFLAGS  += -I$(ROOT)/Core/Inc -funsigned-char $(FP16)
BUILD   := build

# The four FX sources that need the CMSIS saturating intrinsics (__QADD16,
# __SSAT, __PKHBT) get them from the render harness's shim, the same one
# test/engine/build.sh uses, so there is one definition of them in the tree.
# They are original firmware code and do not compile warning-free, so they are
# built with -w and only the test file carries -Werror. _GNU_SOURCE is for M_PI,
# which 1PoleLp.h uses and which is not in standard C11.
FXINC  := -I$(ROOT)/test/engine/shim -I$(ROOT)/Drivers/CMSIS/Include \
          -I$(ROOT)/Drivers/CMSIS/Device/ST/STM32F7xx/Include \
          -I$(ROOT)/Drivers/STM32F7xx_HAL_Driver/Inc
FXDEFS := -DSTM32F765xx -DUSE_HAL_DRIVER -D_GNU_SOURCE \
          -include $(ROOT)/test/engine/shim/host_cmsis.h
FXOBJ  := $(BUILD)/fx_Distortion.o $(BUILD)/fx_Compressor.o $(BUILD)/fx_Ringmod.o \
          $(BUILD)/fx_Delay.o $(BUILD)/fx_FxRamBuffer.o $(BUILD)/fx_1PoleLp.o

.PHONY: test clean
test: $(BUILD)/test_sysex_codec $(BUILD)/test_cpu_meter $(BUILD)/test_reverb $(BUILD)/test_freeze $(BUILD)/test_feedback_fm $(BUILD)/test_seq_condition $(BUILD)/test_fx_mono $(BUILD)/test_usb_midi_in
	./$(BUILD)/test_sysex_codec
	./$(BUILD)/test_cpu_meter
	./$(BUILD)/test_reverb
	./$(BUILD)/test_freeze
	./$(BUILD)/test_feedback_fm
	./$(BUILD)/test_seq_condition
	./$(BUILD)/test_fx_mono
	./$(BUILD)/test_usb_midi_in

$(BUILD)/test_feedback_fm: test_feedback_fm.c $(ROOT)/Core/Src/Soundengine/DSPAudio/FeedbackFm.c $(ROOT)/Core/Inc/Soundengine/DSPAudio/FeedbackFm.h $(ROOT)/Core/Inc/Preset/KitEngineFormat.h $(ROOT)/Core/Src/Sysex/SysexCodec.c
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ test_feedback_fm.c $(ROOT)/Core/Src/Soundengine/DSPAudio/FeedbackFm.c $(ROOT)/Core/Src/Sysex/SysexCodec.c -lm

$(BUILD)/test_seq_condition: test_seq_condition.c $(ROOT)/Core/Src/Soundengine/Sequencer/SeqCondition.c $(ROOT)/Core/Inc/Soundengine/Sequencer/SeqCondition.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ test_seq_condition.c $(ROOT)/Core/Src/Soundengine/Sequencer/SeqCondition.c

$(BUILD)/test_sysex_codec: test_sysex_codec.c $(ROOT)/Core/Src/Sysex/SysexCodec.c $(ROOT)/Core/Inc/Sysex/SysexCodec.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ test_sysex_codec.c $(ROOT)/Core/Src/Sysex/SysexCodec.c

$(BUILD)/test_cpu_meter: test_cpu_meter.c $(ROOT)/Core/Src/Soundengine/CpuMeter.c $(ROOT)/Core/Inc/Soundengine/CpuMeter.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -DCPU_METER_NO_HW -o $@ test_cpu_meter.c $(ROOT)/Core/Src/Soundengine/CpuMeter.c

$(BUILD)/test_reverb: test_reverb.c $(ROOT)/Core/Src/Soundengine/DSPAudio/FX/Reverb.c $(ROOT)/Core/Inc/Soundengine/DSPAudio/FX/Reverb.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ test_reverb.c $(ROOT)/Core/Src/Soundengine/DSPAudio/FX/Reverb.c -lm

$(BUILD)/test_freeze: test_freeze.c $(ROOT)/Core/Src/Soundengine/DSPAudio/FX/Freeze.c $(ROOT)/Core/Inc/Soundengine/DSPAudio/FX/Freeze.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ test_freeze.c $(ROOT)/Core/Src/Soundengine/DSPAudio/FX/Freeze.c -lm

$(BUILD)/fx_1PoleLp.o: $(ROOT)/Core/Src/Soundengine/DSPAudio/1PoleLp.c
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -w $(FXINC) $(FXDEFS) -c -o $@ $<

$(BUILD)/fx_%.o: $(ROOT)/Core/Src/Soundengine/DSPAudio/FX/%.c
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -w $(FXINC) $(FXDEFS) -c -o $@ $<

# ST's core_cm7.h casts between uint32_t and pointers, which is exact on the
# 32-bit target and a warning on a 64-bit host. The test file keeps -Werror for
# its own code; these two are the vendor header's and are not about this test.
$(BUILD)/test_fx_mono: test_fx_mono.c $(FXOBJ)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast \
	      $(FXINC) $(FXDEFS) -o $@ test_fx_mono.c $(FXOBJ) -lm

# The USB receive path as the device runs it: ST's class driver, the interface
# file and the queue. Vendor code, so -w here too, and gnu11 for its asm.
USBLIB := $(ROOT)/Middlewares/JS/STM32_USB_Device_Library
USBINC := -I$(ROOT)/USB_DEVICE_MIDI/App -I$(ROOT)/USB_DEVICE_MIDI/Target -I$(USBLIB)/Core/Inc -I$(USBLIB)/Class/CDC/Inc
USBSRC := $(USBLIB)/Class/CDC/Src/usbd_cdc.c $(ROOT)/USB_DEVICE_MIDI/App/usbd_cdc_if.c \
          $(ROOT)/Core/Src/Soundengine/USB/usb_manager.c

$(BUILD)/test_usb_midi_in: test_usb_midi_in.c $(USBSRC) $(ROOT)/Core/Inc/Soundengine/USB/usb_manager.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -std=gnu11 -w $(FXINC) $(USBINC) $(FXDEFS) -o $@ test_usb_midi_in.c $(USBSRC)

clean:
	rm -rf $(BUILD)
