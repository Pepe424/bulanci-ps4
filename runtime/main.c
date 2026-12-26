#include "runtime.h"
#include "../platform/platform.h"
int main(void) {
    char exe[600];
    if (plat_init()) return 1;
    snprintf(exe, sizeof exe, "%s/bulanci.exe", plat_data_dir());
    if (rt_init(exe)) { plat_fatal("Chybi nebo je poskozen soubor bulanci.exe"); return 1; }
    rt_run();
    plat_exit(0);
}
