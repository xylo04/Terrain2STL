#ifndef TERRAIN2STL_SRTM_H
#define TERRAIN2STL_SRTM_H

#include <stdio.h>

#define SRTM_INTERVALS 1200

typedef struct {
	const char *directory;
	FILE *tile;
	int south, west;
} SrtmReader;

// lon must be normalized to [-180, 180). Return 0 on invalid or missing data.
int sampleSrtm(SrtmReader *reader, double lat, double lon,
		double *height, double *zeroWeight);

#endif
