CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Werror
CPPFLAGS += -I../../apps/examples/uart_wifi_bridge
PROTOCOL_SOURCE = ../../apps/examples/uart_wifi_bridge/bridge_protocol.c

.PHONY: all clean

all: host_bridge_tty

host_bridge_tty: host_bridge_tty.c $(PROTOCOL_SOURCE)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $^

clean:
	rm -f host_bridge_tty
