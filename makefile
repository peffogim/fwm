CC = gcc
FLAG = -Wall -Wextra -lX11 -lXinerama
SRC = gwm.c
DEST = gwm

all:
	$(CC) $(FLAG) $(SRC) -o $(DEST)

run:
	Xephyr :1 -screen 1280x800 &
