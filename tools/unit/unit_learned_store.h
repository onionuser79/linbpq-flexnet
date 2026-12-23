/* v2.13: learned[] routes live in a block of their own (flex_tables_alloc),
 * so a test that declares FlexNetLearned[] must give each slot storage —
 * and re-bind it after memsetting the array, which drops the pointers.
 * Include after FlexNetLearned[] and FLEXNET_LEARNED_ROUTE are declared. */
#ifndef UNIT_LEARNED_STORE_H
#define UNIT_LEARNED_STORE_H
static int g_flex_max_sessions = FLEXNET_MAX_SESSIONS;
static int g_flex_max_routes   = FLEXNET_MAX_LEARNED_PER_NEIGHBOUR;
static struct FLEXNET_LEARNED_ROUTE
    unit_lr_store[FLEXNET_MAX_SESSIONS][FLEXNET_MAX_LEARNED_PER_NEIGHBOUR];

static void unit_bind_learned(void)
{
    memset(unit_lr_store, 0, sizeof(unit_lr_store));
    for (int i = 0; i < g_flex_max_sessions; i++)
        FlexNetLearned[i].routes = unit_lr_store[i];
    (void)g_flex_max_routes;
}
#endif
