/****************************************************************************
 *
 * Copyright 2026 Samsung Electronics All Rights Reserved.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
 * either express or implied. See the License for the specific
 * language governing permissions and limitations under the License.
 *
 ****************************************************************************/
/****************************************************************************
 * pm/pm_wakeup.c
 *
 * The wake-up sources of the PM sleep.  The PM keeps the watchdogs started
 * with pm_wd_start() in a list sorted by expiration time, and pm_idle()
 * programs the wake-up timer of the board for the earliest one before it
 * enters the sleep.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <tinyara/config.h>

#include <errno.h>

#include <tinyara/clock.h>
#include <tinyara/irq.h>
#include <tinyara/list.h>
#include <tinyara/wdog.h>
#include <tinyara/pm/pm.h>

#include "pm.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* The running PM watchdogs, sorted by expiration time.  The list is
 * protected by the critical section, which wd_expiration() also holds while
 * it calls __pm_wd_expire().
 */

static struct list_node g_pm_wdlist = LIST_INITIAL_VALUE(g_pm_wdlist);

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/****************************************************************************
 * Name: __pm_wd_insert
 *
 * Description:
 *   Insert a started PM watchdog into g_pm_wdlist in the order of its
 *   expiration time, with the rule wd_insert() uses for the active
 *   watchdogs: the watchdog goes before the first entry that expires later,
 *   so entries with the same expiration keep their start order.
 *
 * Input Parameters:
 *   pmwd - The PM watchdog, just started.
 *
 * Assumptions:
 *   Called inside the critical section.
 *
 ****************************************************************************/

static void __pm_wd_insert(FAR struct pm_wdog_s *pmwd)
{
	FAR struct pm_wdog_s *curr;

	list_for_every_entry(&g_pm_wdlist, curr, struct pm_wdog_s, node) {
		if (!clock_compare(curr->wdog.expired, pmwd->wdog.expired)) {
			break;
		}
	}

	list_add_before(&curr->node, &pmwd->node);
}

/****************************************************************************
 * Name: __pm_wd_expire
 *
 * Description:
 *   Expiry function of every PM watchdog.  wd_expiration() has already
 *   taken the watchdog off the active watchdogs, so take it off
 *   g_pm_wdlist too before calling the function of the owner, which may
 *   start it again.
 *
 * Input Parameters:
 *   arg - The PM watchdog.
 *
 * Assumptions:
 *   Runs in the context of the timer interrupt, inside the critical section
 *   of wd_expiration().
 *
 ****************************************************************************/

static void __pm_wd_expire(wdparm_t arg)
{
	FAR struct pm_wdog_s *pmwd = (FAR struct pm_wdog_s *)arg;

	list_delete(&pmwd->node);
	pmwd->func(pmwd->arg);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: pm_wd_start
 *
 * Description:
 *   Start a watchdog that also wakes the board from the PM sleep.  See
 *   include/tinyara/pm/pm.h.
 *
 ****************************************************************************/

int pm_wd_start(FAR struct pm_wdog_s *pmwd, clock_t delay, wdentry_t func, wdparm_t arg)
{
	irqstate_t flags;
	int ret;

	/* Check the arguments as wd_start() does */

	if (pmwd == NULL || func == NULL || delay > WDOG_MAX_DELAY) {
		return -EINVAL;
	}

	flags = enter_critical_section();

	/* A running watchdog is restarted.  Take it off the list first, so that
	 * it goes back in the order of its new expiration time.
	 */

	if (list_in_list(&pmwd->node)) {
		list_delete(&pmwd->node);
	}

	pmwd->func = func;
	pmwd->arg = arg;

	ret = wd_start_abstick(&pmwd->wdog, clock_delay2abstick(delay), __pm_wd_expire, (wdparm_t)pmwd);
	if (ret == OK) {
		__pm_wd_insert(pmwd);
	}

	leave_critical_section(flags);
	return ret;
}

/****************************************************************************
 * Name: pm_wd_cancel
 *
 * Description:
 *   Stop a watchdog started by pm_wd_start().  See
 *   include/tinyara/pm/pm.h.
 *
 ****************************************************************************/

int pm_wd_cancel(FAR struct pm_wdog_s *pmwd)
{
	irqstate_t flags;
	int ret;

	if (pmwd == NULL) {
		return -EINVAL;
	}

	flags = enter_critical_section();

	if (list_in_list(&pmwd->node)) {
		list_delete(&pmwd->node);
	}

	ret = wd_cancel(&pmwd->wdog);

	leave_critical_section(flags);
	return ret;
}

/****************************************************************************
 * Name: pm_wakeup_getdelay
 *
 * Description:
 *   Return the delay until the earliest wake-up source of the PM expires.
 *   See pm/pm.h.
 *
 ****************************************************************************/

clock_t pm_wakeup_getdelay(void)
{
	FAR struct pm_wdog_s *head;
	irqstate_t flags;
	sclock_t delay;
	clock_t timer;
	clock_t ret = 0;

	flags = enter_critical_section();

	if (!list_is_empty(&g_pm_wdlist)) {
		head = list_first_entry(&g_pm_wdlist, struct pm_wdog_s, node);

		/* A watchdog that is already due expires from the next tick.
		 * Report at least one tick so that it is not taken as "none".
		 */

		delay = (sclock_t)(head->wdog.expired - clock_systime_ticks());
		ret = delay > 0 ? (clock_t)delay : 1;
	}

	/* The earlier of the first watchdog and the first POSIX timer */

	timer = pm_timer_getdelay();
	if (timer != 0 && (ret == 0 || timer < ret)) {
		ret = timer;
	}

	leave_critical_section(flags);
	return ret;
}
