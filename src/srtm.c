#include <math.h>
#include <stdlib.h>
#include "srtm.h"

#define SAMPLES (SRTM_INTERVALS + 1)

static int openTile(SrtmReader *reader, int south, int west)
{
	if (reader->tile && reader->south == south && reader->west == west)
		return 1;
	if (reader->tile)
		fclose(reader->tile);
	reader->tile = NULL;

	const char *format = "%s/%c%02d%c%03d.hgt";
	char ns = south < 0 ? 'S' : 'N', ew = west < 0 ? 'W' : 'E';
	int length = snprintf(NULL, 0, format, reader->directory, ns, abs(south), ew, abs(west));
	if (length < 0)
		return 0;
	char *path = malloc((size_t)length + 1);
	if (!path)
		return 0;
	snprintf(path, (size_t)length + 1, format, reader->directory, ns, abs(south), ew, abs(west));
	FILE *tile = fopen(path, "rb");
	if (!tile) {
		perror(path);
	} else if (fseek(tile, 0, SEEK_END) || ftell(tile) != 2L*SAMPLES*SAMPLES) {
		fprintf(stderr, "%s: expected a 1201 x 1201 SRTM3 HGT tile\n", path);
		fclose(tile);
		tile = NULL;
	}
	free(path);
	reader->tile = tile;
	reader->south = south;
	reader->west = west;
	return tile != NULL;
}

int sampleSrtm(SrtmReader *reader, double lat, double lon,
		double *height, double *zeroWeight)
{
	int south = (int)floor(lat), west = (int)floor(lon);
	if (!openTile(reader, south, west))
		return 0;

	// SRTM stores the north row first and duplicates border samples in adjacent tiles.
	double x = (lon - west)*SRTM_INTERVALS, y = (south + 1 - lat)*SRTM_INTERVALS;
	int col = (int)fmin(x, SRTM_INTERVALS - 1), row = (int)fmin(y, SRTM_INTERVALS - 1);
	double fx = x - col, fy = y - row;
	*height = 0;
	*zeroWeight = 0;
	for (int j = 0; j < 2; j++) {
		double wy = j ? fy : 1 - fy;
		if (wy == 0)
			continue;
		unsigned char data[4];
		long offset = 2L*((row + j)*SAMPLES + col);
		if (fseek(reader->tile, offset, SEEK_SET) || fread(data, 1, 4, reader->tile) != 4)
			return 0;
		for (int i = 0; i < 2; i++) {
			double weight = wy*(i ? fx : 1 - fx);
			if (weight == 0)
				continue;
			int h = 256*data[2*i] + data[2*i + 1];
			if (h == 32768)
				return 0; // SRTM void sentinel, not a terrain height.
			if (h > 32767)
				h -= 65536;
			*height += weight*h;
			if (h == 0)
				*zeroWeight += weight;
		}
	}
	return 1;
}
