#include "lib/util.h"

int main(int argc, char** argv) {
    long start = 1, step = 1, last = 0;
    if (argc == 2) {
        last = atol(argv[1]);
    } else if (argc == 3) {
        start = atol(argv[1]);
        last = atol(argv[2]);
    } else if (argc == 4) {
        start = atol(argv[1]);
        step = atol(argv[2]);
        last = atol(argv[3]);
    } else {
        printf("usage: seq [first [step]] last\n");
        return 1;
    }
    if (step == 0) {
        printf("seq: step must not be zero\n");
        return 1;
    }
    if (step > 0) {
        for (long v = start; v <= last; v += step) {
            printf("%ld\n", v);
            if (v > last - step) break;
        }
    } else {
        for (long v = start; v >= last; v += step) {
            printf("%ld\n", v);
            if (v < last - step) break;
        }
    }
    return 0;
}
