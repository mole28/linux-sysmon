CC      = gcc
CFLAGS  = -Wall -Wextra -g -Iinc
LDFLAGS = -lrt

BIN_DIR = bin
SRC_DIR = src
INC_DIR = inc

TARGETS = $(BIN_DIR)/sysmond \
          $(BIN_DIR)/mem_sensor \
          $(BIN_DIR)/cpu_sensor \
          $(BIN_DIR)/proc_sensor

.PHONY: all clean

all: $(BIN_DIR) $(TARGETS)

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

$(BIN_DIR)/%: $(SRC_DIR)/%.c $(INC_DIR)/sysmon_ipc.h
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS)

clean:
	rm -rf $(BIN_DIR)
