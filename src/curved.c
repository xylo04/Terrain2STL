#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <proj.h>
#include "curved.h"
#include "srtm.h"
#include "STLWriter.h"

static double number(const char *text)
{
	char *end;
	double value = strtod(text, &end);
	return end != text && !*end && isfinite(value) ? value : NAN;
}

static int positiveInt(double value)
{
	return value >= 1 && value <= INT_MAX && floor(value) == value;
}

static PJ *createProjection(PJ_CONTEXT *context, double lat, double lon)
{
	const char *grids[] = {"us_nga_egm96_15.tif", "egm96_15.gtx"};
	char pipeline[512];
	proj_context_set_enable_network(context, 0);
	PJ_LOG_LEVEL log = proj_log_level(context, PJ_LOG_NONE);
	PJ *projection = NULL;
	for (size_t i = 0; i < sizeof grids / sizeof *grids; i++) {
		snprintf(pipeline, sizeof pipeline,
			"+proj=pipeline +step +proj=unitconvert +xy_in=deg +xy_out=rad "
			"+step +proj=vgridshift +grids=%s +multiplier=1 "
			"+step +proj=cart +ellps=WGS84 +step +proj=topocentric "
			"+ellps=WGS84 +lat_0=%.15g +lon_0=%.15g +h_0=0", grids[i], lat, lon);
		projection = proj_create(context, pipeline);
		if (projection)
			break;
	}
	proj_log_level(context, log);
	return projection;
}

static double normalizeLongitude(double lon)
{
	lon = remainder(lon, 360);
	return lon == 180 ? -180 : lon;
}

static vect3 bottom(vect3 v)
{
	v.z = 0;
	return v;
}

// Edge a->b follows the counterclockwise top perimeter.
static void writeWall(FILE *stl, vect3 a, vect3 b)
{
	addTriangle(stl, createTriangle(a, bottom(a), bottom(b)));
	addTriangle(stl, createTriangle(a, bottom(b), b));
}

static double horizontalArea(vect3 a, vect3 b, vect3 c)
{
	return ((double)b.x-a.x)*((double)c.y-a.y) - ((double)b.y-a.y)*((double)c.x-a.x);
}

int generateCurvedSTL(char **argv)
{
	double nwLat = number(argv[1]), nwLon = number(argv[2]);
	double w = number(argv[3]), h = number(argv[4]), exaggeration = number(argv[5]);
	double rotation = number(argv[6]), water = number(argv[7]), base = number(argv[8]);
	double step = number(argv[9]);
	if (!(fabs(nwLat) < 90 && fabs(nwLon) <= 180 && positiveInt(w) && w >= 2 &&
	      positiveInt(h) && positiveInt(step) && isfinite(rotation) &&
	      exaggeration > 0 && water >= 0 && base > 0 && base <= FLT_MAX)) {
		fprintf(stderr, "Invalid curved-mode parameters (requires width >= 2, height >= 1, "
			"step >= 1, positive vertical scaling and base height, and nonnegative water drop).\n");
		return 1;
	}

	double radians = remainder(rotation, 360)*(acos(-1.0)/180);
	double u = step*cos(radians)/SRTM_INTERVALS, v = step*sin(radians)/SRTM_INTERVALS;
	double halfLatSpan = (h*fabs(u) + (w-1)*fabs(v))/2;
	double halfLonSpan = ((w-1)*fabs(u) + h*fabs(v))/2;
	double centerLat = nwLat + (-h*u + (w-1)*v)/2;
	double centerLon = nwLon + ((w-1)*u + h*v)/2;
	// This is a local patch, not a globe or polar cap. Stay well inside the
	// visible hemisphere so ordinary terrain projects to a single footprint.
	if (halfLatSpan > 15 || halfLonSpan > 15 || fabs(centerLat) + halfLatSpan >= 90) {
		fprintf(stderr, "Curved mode requires a patch within 30 degrees of latitude and longitude, away from the poles.\n");
		return 1;
	}
	int width = (int)w, height = (int)h;
	uint64_t count = (uint64_t)width*((uint64_t)height + 1);
	uint64_t triangles = 4*((uint64_t)(width-1)*height + (width-1) + height);
	if (count > SIZE_MAX / sizeof(vect3) || triangles > INT_MAX) {
		fprintf(stderr, "Curved mesh is too large.\n");
		return 1;
	}

	int result = 1;
	SrtmReader reader = {.directory = argv[10]};
	vect3 *mesh = NULL;
	PJ_CONTEXT *context = proj_context_create();
	if (!context) {
		fprintf(stderr, "Unable to create PROJ context.\n");
		return 1;
	}
	PJ *projection = createProjection(context, centerLat, normalizeLongitude(centerLon));
	if (!projection) {
		fprintf(stderr, "Unable to initialize the EGM96 transform. Install us_nga_egm96_15.tif or egm96_15.gtx in the PROJ data path.\n");
		goto done;
	}
	mesh = malloc((size_t)count * sizeof *mesh);
	if (!mesh) {
		fprintf(stderr, "Unable to allocate curved mesh.\n");
		goto done;
	}

	// Use the legacy nominal print scale for all three axes. Exaggerate the
	// SRTM relief before PROJ adds the unscaled geoid shift and curvature.
	double metresPerMm = 92.7*step;
	float minZ = INFINITY;
	for (int row = 0; row <= height; row++) {
		int y = row - height;
		for (int x = 0; x < width; x++) {
			double lat = nwLat + y*u + x*v, lon = normalizeLongitude(nwLon + x*u - y*v);
			double metres, zeroWeight;
			if (!sampleSrtm(&reader, lat, lon, &metres, &zeroWeight)) {
				fprintf(stderr, "Unable to sample SRTM3 at %.8f, %.8f (missing, invalid or void data).\n", lat, lon);
				goto done;
			}
			double relief = exaggeration*metres - zeroWeight*water*metresPerMm;
			PJ_COORD coord = proj_trans(projection, PJ_FWD, proj_coord(lon, lat, relief, 0));
			if (!(fabs(coord.xyz.x/metresPerMm) <= FLT_MAX && fabs(coord.xyz.y/metresPerMm) <= FLT_MAX &&
			      fabs(coord.xyz.z/metresPerMm) <= FLT_MAX)) {
				fprintf(stderr, "WGS84 projection failed at %.8f, %.8f.\n", lat, lon);
				goto done;
			}
			vect3 point = {coord.xyz.x/metresPerMm, coord.xyz.y/metresPerMm, coord.xyz.z/metresPerMm};
			mesh[(size_t)row*width + x] = point;
			minZ = fminf(minZ, point.z);
		}
	}
	for (size_t i = 0; i < count; i++) {
		double z = (double)mesh[i].z - minZ + base;
		if (!(z >= FLT_MIN && z <= FLT_MAX)) {
			fprintf(stderr, "Curved mesh height does not fit in STL coordinates.\n");
			goto done;
		}
		mesh[i].z = z;
	}
	for (int row = 0; row < height; row++) {
		const vect3 *s = mesh + (size_t)row*width, *n = s + width;
		for (int x = 0; x < width-1; x++) {
			if (horizontalArea(s[x], s[x+1], n[x+1]) <= 0 ||
			    horizontalArea(s[x], n[x+1], n[x]) <= 0) {
				fprintf(stderr, "Curved mesh folded in the print plane; reduce the extent or exaggeration.\n");
				goto done;
			}
		}
	}

	FILE *stl = fopen(argv[11], "wb");
	if (!stl) {
		perror(argv[11]);
		goto done;
	}
	startSTLfile(stl, (int)triangles);
	for (int row = 0; row < height; row++) {
		const vect3 *s = mesh + (size_t)row*width, *n = s + width;
		for (int x = 0; x < width-1; x++) {
			vect3 a = s[x], b = s[x+1], c = n[x+1], d = n[x];
			addTriangle(stl, createTriangle(a, b, c));
			addTriangle(stl, createTriangle(a, c, d));
			// Use the same grid at Z=0; a perimeter fan could cross a concave edge.
			addTriangle(stl, createTriangle(bottom(a), bottom(c), bottom(b)));
			addTriangle(stl, createTriangle(bottom(a), bottom(d), bottom(c)));
			if (row == 0)
				writeWall(stl, a, b);
			if (row == height-1)
				writeWall(stl, c, d);
		}
		writeWall(stl, s[width-1], n[width-1]);
		writeWall(stl, n[0], s[0]);
	}
	int writeError = ferror(stl);
	if (fclose(stl) || writeError)
		fprintf(stderr, "Failed writing %s\n", argv[11]);
	else
		result = 0;

done:
	if (reader.tile)
		fclose(reader.tile);
	free(mesh);
	proj_destroy(projection);
	proj_context_destroy(context);
	return result;
}
