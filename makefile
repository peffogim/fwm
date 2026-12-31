CC = gcc
FLAG = -Wall -Wextra -lX11 -lXinerama
SRC = fwm.c
DEST = fwm

all:
	$(CC) $(FLAG) $(SRC) -o $(DEST)

run:
	Xephyr :1 -screen 1280x800 &
	sleep 1
	DISPLAY=:1 ./fwm

duo:
	Xephyr :1 +xinerama -screen 800x600+0+0 -screen 800x600+800+0 -ac &
	sleep 1
	DISPLAY=:1 ./fwm

stop:
	pkill -f "Xephyr :1" || true
