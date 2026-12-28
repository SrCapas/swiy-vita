/* scar_fiber.h - the engine's fibers (core::Fiber, 00762910..00762c70) as host coroutines.
 *
 * hooks.def: HOOK(00762ab0, scar_fiber_switch)      core::Fiber::Switch(to)
 *            HOOK(00762a40, scar_fiber_destroy)     core::Fiber::~Fiber
 * scar_engine_init / scar_engine_report call these two. */
#ifndef SCAR_FIBER_H
#define SCAR_FIBER_H

void scar_fiber_init(void);
void scar_fiber_report(void);

#endif