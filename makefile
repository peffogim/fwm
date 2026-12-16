CC = gcc
FLAG = -Wall -Wextra -lX11 -lXinerama
SRC = fwm.c
DEST = fwm

all:
	$(CC) $(FLAG) $(SRC) -o $(DEST)

run:
	Xephyr :1 -screen 1280x800 &
