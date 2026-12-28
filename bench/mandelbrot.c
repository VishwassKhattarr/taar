// The same program as examples/mandelbrot.taar, one thread, for comparison.
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static long steps(double cx, double cy, long limit) {
    double x = 0, y = 0; long n = 0;
    while (n < limit && x * x + y * y <= 4.0) { double next = x * x - y * y + cx; y = 2.0 * x * y + cy; x = next; n++; }
    return n;
}
int main(void) {
    long w = 1200, h = 800, limit = 1000, inside = 0; long* image = calloc(w * h, sizeof *image);
    struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
    for (long y = 0; y < h; y++) for (long x = 0; x < w; x++) {
        image[y * w + x] = steps((double)x / w * 3.0 - 2.0, (double)y / h * 2.0 - 1.0, limit);
        if (image[y * w + x] == limit) inside++;
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    printf("inside: %ld\nseconds: %.4f\n", inside, (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) * 1e-9);
}
