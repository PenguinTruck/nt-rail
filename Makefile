RAIL_SRCS := src/nt_rail_client.c src/rail_shm.c src/rail_win.c src/rail_paint.c src/rail_icon.c src/rail_embed.c src/rail_geom_cache.c src/rail_input.c src/rail_rdp.c src/nt_clip.c src/nt_clip_files.c src/rail_xdnd.c
RAIL_HDRS := src/rail_internal.h src/nt_clip.h src/nt_clip_files.h src/rail_xdnd.h common/video_protocol.h common/shm_video.h common/vk_protocol.h

all: nt-rail-client nt-x11-client

nt-rail-client: $(RAIL_SRCS) $(RAIL_HDRS)
	gcc -O2 -Wall -Wextra -o $@ $(RAIL_SRCS) $$(pkg-config --cflags --libs freerdp3 freerdp-client3 winpr3 libpng xfixes xi) -lX11 -lXext -lXrandr -lXcursor -pthread

nt-x11-client: src/nt_x11_client.c common/protocol.h
	gcc -O2 -Wall -Wextra -o $@ src/nt_x11_client.c -lX11 -lXext

test: nt-rail-client
	python3 tests/test_rail_client.py

clean:
	rm -f nt-rail-client nt-x11-client

.PHONY: all test clean
