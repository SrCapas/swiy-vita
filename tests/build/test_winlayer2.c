/* second unit of test_winlayer.c: symbols that other units see as weak, as the core and a pack do */
int weak_present(int x) { return 2 * x; }
int weak_overridden(void) { return 2; }
