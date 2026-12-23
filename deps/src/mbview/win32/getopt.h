/* iGMT: MSVC has no getopt.h. mbeditviz_init (mbeditviz_prog.c) parses a command line with
   getopt_long; the viewer hands it none (argc 0), so the loop ends at once and nothing is parsed. */
#ifndef MBEVQ_GETOPT_H_
#define MBEVQ_GETOPT_H_

struct option {
	const char *name;
	int has_arg;
	int *flag;
	int val;
};
#define no_argument 0
#define required_argument 1
#define optional_argument 2

static char *optarg = 0;
static int optind = 1;

static int getopt_long(int argc, char *const argv[], const char *optstring, const struct option *longopts,
                       int *longindex) {
	(void)argc;
	(void)argv;
	(void)optstring;
	(void)longopts;
	(void)longindex;
	return -1;
}

#endif /* MBEVQ_GETOPT_H_ */
