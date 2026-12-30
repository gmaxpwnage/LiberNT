#define STANDALONE
#include <apitest.h>

extern void func_Session(void);

const struct test winetest_testlist[] =
{
    { "Session", func_Session },
    { 0, 0 }
};
