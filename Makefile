SOURCES = src/elevstl.c src/STLWriter.c src/elevation.c

ifeq ($(WITH_PROJ),1)
SOURCES += src/curved.c src/srtm.c
PROJ_CFLAGS = -DWITH_PROJ $(shell pkg-config --cflags proj)
PROJ_LIBS = $(shell pkg-config --libs proj)
endif

.PHONY: default
default:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PROJ_CFLAGS) $(SOURCES) $(LDFLAGS) -o celevstl $(PROJ_LIBS) -lm
