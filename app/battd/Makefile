CC      := arm-none-linux-gnueabihf-gcc
CFLAGS  := -O2 -Wall
LDFLAGS := -lm
SRCS    := main.c sensor.c ipc_server.c
TARGET  := battd

all: $(TARGET)

$(TARGET): $(SRCS) battd.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

clean:
	rm -f $(TARGET)