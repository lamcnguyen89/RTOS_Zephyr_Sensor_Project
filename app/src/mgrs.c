#include <math.h>

#include "mgrs.h"

#define WGS84_RADIUS 6378137.0
#define WGS84_FLATTENING (1.0 / 298.257223563)
#define RAD_PER_DEG 0.017453292519943295
#define GRID_SIZE 100000U
#define GRID_SIZE_DM (10U * GRID_SIZE)

static unsigned int utm_zone(double latitude, double longitude)
{
	/* Norway and Svalbard have wider or shifted zones. */
	if (latitude >= 56 && latitude < 64 && longitude >= 3 && longitude < 12) {
		return 32;
	}
	if (latitude >= 72 && longitude >= 0 && longitude < 42) {
		return 31 + 2 * (unsigned int)((longitude + 3) / 12);
	}
	return (unsigned int)(((int)floor(longitude) + 186) / 6);
}

static bool utm_grid(double latitude, double longitude, struct mgrs_coordinate *grid)
{
	static const char latitude_bands[] = "CDEFGHJKLMNPQRSTUVWX";
	static const char columns[][9] = {"ABCDEFGH", "JKLMNPQR", "STUVWXYZ"};
	static const char rows[] = "ABCDEFGHJKLMNPQRSTUV";
	unsigned int zone = utm_zone(latitude, longitude);
	double phi = latitude * RAD_PER_DEG;
	double lambda = (longitude - (6.0 * zone - 183)) * RAD_PER_DEG;
	double eccentricity = sqrt(WGS84_FLATTENING * (2 - WGS84_FLATTENING));
	double n = WGS84_FLATTENING / (2 - WGS84_FLATTENING);
	double n2 = n * n;
	double n3 = n2 * n;
	double n4 = n2 * n2;
	double n5 = n4 * n;
	double n6 = n3 * n3;

	/* Krüger's transverse Mercator series through sixth order.
	 * Karney, Transverse Mercator with an accuracy of a few nanometers, eqs. 7–14 and 35.
	 */
	double alpha[] = {
		n / 2 - 2 * n2 / 3 + 5 * n3 / 16 + 41 * n4 / 180 - 127 * n5 / 288 +
			7891 * n6 / 37800,
		13 * n2 / 48 - 3 * n3 / 5 + 557 * n4 / 1440 + 281 * n5 / 630 -
			1983433 * n6 / 1935360,
		61 * n3 / 240 - 103 * n4 / 140 + 15061 * n5 / 26880 + 167603 * n6 / 181440,
		49561 * n4 / 161280 - 179 * n5 / 168 + 6601661 * n6 / 7257600,
		34729 * n5 / 80640 - 3418889 * n6 / 1995840,
		212378941 * n6 / 319334400,
	};
	double conformal_tan = sinh(asinh(tan(phi)) - eccentricity * atanh(eccentricity * sin(phi)));
	double xi = atan2(conformal_tan, cos(lambda));
	double eta = asinh(sin(lambda) / hypot(conformal_tan, cos(lambda)));
	double north = xi;
	double east = eta;

	for (unsigned int i = 0; i < sizeof(alpha) / sizeof(alpha[0]); i++) {
		double j = 2.0 * (i + 1);

		north += alpha[i] * sin(j * xi) * cosh(j * eta);
		east += alpha[i] * cos(j * xi) * sinh(j * eta);
	}
	double scale = 0.9996 * WGS84_RADIUS / (1 + n) * (1 + n2 / 4 + n4 / 64 + n6 / 256);
	double x = 500000.0 + scale * east;
	double y = (latitude < 0 ? 10000000.0 : 0.0) + scale * north;

	if (x < GRID_SIZE || x >= 9.0 * GRID_SIZE || y < 0 || y >= 100.0 * GRID_SIZE) {
		return false;
	}
	unsigned int easting_dm = (unsigned int)(x * 10.0);
	unsigned int northing_dm = (unsigned int)(y * 10.0);
	unsigned int band = latitude >= 72 ? 19 : (unsigned int)(((int)floor(latitude) + 80) / 8);
	unsigned int row_shift = zone % 2 == 0 ? 5 : 0;

	*grid = (struct mgrs_coordinate){
		.zone = zone,
		.band = latitude_bands[band],
		.square = {columns[(zone - 1) % 3][easting_dm / GRID_SIZE_DM - 1],
			   rows[(northing_dm / GRID_SIZE_DM + row_shift) % 20]},
		.easting_dm = easting_dm % GRID_SIZE_DM,
		.northing_dm = northing_dm % GRID_SIZE_DM,
	};
	return true;
}

static bool ups_grid(double latitude, double longitude, struct mgrs_coordinate *grid)
{
	/* UPS tile lettering from NGA's Universal Grids and Grid Reference Systems. */
	static const char bands[] = "ABYZ";
	static const char columns[][13] = {"JKLPQRSTUXYZ", "ABCFGHJKLPQR", "RSTUXYZ", "ABCFGHJ"};
	static const char rows[][25] = {"ABCDEFGHJKLMNPQRSTUVWXYZ", "ABCDEFGHJKLMNP"};
	bool north = latitude > 0;
	double eccentricity = sqrt(WGS84_FLATTENING * (2 - WGS84_FLATTENING));
	double phi = fabs(latitude) * RAD_PER_DEG;
	double lambda = longitude * RAD_PER_DEG;
	double conformal = tan((90 - fabs(latitude)) * RAD_PER_DEG / 2) *
			   exp(eccentricity * atanh(eccentricity * sin(phi)));
	double scale = 2 * 0.994 * WGS84_RADIUS /
		       ((1 - WGS84_FLATTENING) * exp(eccentricity * atanh(eccentricity)));
	double radius = scale * conformal;
	/* On the axes, keep exact grid boundaries free of trig roundoff. */
	double east = longitude == 0 || longitude == -180 ? 0 : radius * sin(lambda);
	double northing_delta = fabs(longitude) == 90 ? 0 : radius * cos(lambda);
	double northing = 2000000 + (north ? -northing_delta : northing_delta);
	unsigned int easting_dm = (unsigned int)((2000000 + east) * 10.0);
	unsigned int northing_dm = (unsigned int)(northing * 10.0);
	unsigned int x = easting_dm / GRID_SIZE_DM;
	unsigned int y = northing_dm / GRID_SIZE_DM;
	unsigned int first_tile = north ? 13 : 8;

	if (x < first_tile || y < first_tile || x >= 40 - first_tile || y >= 40 - first_tile) {
		return false;
	}
	bool eastern_half = x >= 20;
	unsigned int band = (north ? 2 : 0) + eastern_half;

	*grid = (struct mgrs_coordinate){
		.band = bands[band],
		.square = {columns[band][x - (eastern_half ? 20 : first_tile)],
			   rows[north][y - first_tile]},
		.easting_dm = easting_dm % GRID_SIZE_DM,
		.northing_dm = northing_dm % GRID_SIZE_DM,
	};
	return true;
}

bool mgrs_from_degrees(double latitude, double longitude, struct mgrs_coordinate *grid)
{
	if (!isfinite(latitude) || !isfinite(longitude) || fabs(latitude) > 90 || fabs(longitude) > 180) {
		return false;
	}
	if (longitude == 180) {
		longitude = -180;
	}
	return latitude >= -80 && latitude < 84 ? utm_grid(latitude, longitude, grid) :
						   ups_grid(latitude, longitude, grid);
}
