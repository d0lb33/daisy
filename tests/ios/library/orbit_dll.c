/* a library of the game's own */
int _fltused;
int __stdcall DllMain(void *h, unsigned why, void *x) { return 1; }
__declspec(dllexport) double orbit_sin(double x) {
    double turns = x / 6.283185307179586, whole = (double)(long long)turns; x -= whole * 6.283185307179586;
    if (x > 3.141592653589793) x -= 6.283185307179586; if (x < -3.141592653589793) x += 6.283185307179586;
    double t = x, sum = x; for (int i = 1; i < 12; i++) { t *= -x * x / ((2 * i) * (2 * i + 1)); sum += t; } return sum;
}
