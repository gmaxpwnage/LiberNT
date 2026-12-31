#define STANDALONE
#include <apitest.h>

extern void func_Adapters(void);
extern void func_Session(void);

const struct test winetest_testlist[] =
{
    { "Adapters", func_Adapters },
    { "Session", func_Session },
    { 0, 0 }
};
