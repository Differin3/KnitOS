#ifndef _MATH_H
#define _MATH_H
#define HUGE_VAL 1.7976931348623157e+308
#define INFINITY 1.7976931348623157e+308
#define NAN 0.0/0.0
#define isnan(x) ((x) != (x))
#define isinf(x) (((x) == INFINITY) || ((x) == -INFINITY))
#define isfinite(x) (!isnan(x) && !isinf(x))
double fabs(double);
double floor(double);
double ceil(double);
double fmod(double, double);
double sqrt(double);
double pow(double, double);
double exp(double);
double log(double);
double log10(double);
double log2(double);
double sin(double);
double cos(double);
double tan(double);
double asin(double);
double acos(double);
double atan(double);
double atan2(double, double);
double sinh(double);
double cosh(double);
double tanh(double);
double ldexp(double, int);
double frexp(double, int*);
double modf(double, double*);
double fmin(double, double);
double fmax(double, double);
double copysign(double, double);
double trunc(double);
double round(double);
#endif
