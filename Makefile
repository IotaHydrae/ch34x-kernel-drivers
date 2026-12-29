ifneq ($(KERNELRELEASE),)
obj-m := ch34x-mfd.o
ch34x-mfd-y := usb.o spi.o i2c.o gpio.o
else
KERNELDIR ?= /lib/modules/$(shell uname -r)/build

.PHONY: all modules clean compile_commands.json
all: modules

modules clean compile_commands.json:
	$(MAKE) -C "$(KERNELDIR)" M="$(CURDIR)" $@
endif
