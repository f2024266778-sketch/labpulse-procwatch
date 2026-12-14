CC      = gcc
CFLAGS  = -std=c11 -Wall -Wextra -Werror -O2
TARGET  = proc_core

all: $(TARGET)

$(TARGET): proc_core.c
	$(CC) $(CFLAGS) -o $@ $<

test: $(TARGET)
	bash tests/smoke.sh

valgrind: $(TARGET)
	valgrind --leak-check=full --show-leak-kinds=all --error-exitcode=1 ./$(TARGET) --list > /dev/null

clean:
	rm -f $(TARGET)

.PHONY: all test valgrind clean
