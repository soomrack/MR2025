MCU       = atmega328p
F_CPU     = 16000000UL
BAUD      = 9600

TARGET    = car
SRC       = src/main.c src/imu.c
INC_DIR   = inc
BUILD_DIR = build

CC        = avr-gcc
OBJCOPY   = avr-objcopy
OBJDUMP   = avr-objdump
SIZE      = avr-size
AVRDUDE   = avrdude

PORT         ?= /dev/ttyACM0
PROGRAMMER   ?= arduino
AVRDUDE_BAUD ?= 115200

CFLAGS   = -mmcu=$(MCU) -DF_CPU=$(F_CPU) -Os -Wall -Wextra \
           -ffunction-sections -fdata-sections -I$(INC_DIR)
LDFLAGS  = -mmcu=$(MCU) -Wl,--gc-sections

.PHONY: all flash clean size disasm

all: $(BUILD_DIR)/$(TARGET).hex

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/$(TARGET).elf: $(SRC) $(INC_DIR)/includefile.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(SRC)

$(BUILD_DIR)/$(TARGET).hex: $(BUILD_DIR)/$(TARGET).elf
	$(OBJCOPY) -O ihex -R .eeprom $< $@
	$(SIZE) --mcu=$(MCU) --format=avr $<

size: $(BUILD_DIR)/$(TARGET).elf
	$(SIZE) --mcu=$(MCU) --format=avr $<

disasm: $(BUILD_DIR)/$(TARGET).elf
	$(OBJDUMP) -d -S $< | less

flash: $(BUILD_DIR)/$(TARGET).hex
	$(AVRDUDE) -p $(MCU) -c $(PROGRAMMER) -P $(PORT) -b $(AVRDUDE_BAUD) \
	           -U flash:w:$<:i

clean:
	rm -rf $(BUILD_DIR)

check:
	@command -v $(CC)      >/dev/null 2>&1 || { echo "Нет $(CC)";      exit 1; }
	@command -v $(AVRDUDE) >/dev/null 2>&1 || { echo "Нет $(AVRDUDE)"; exit 1; }
	@echo "OK"