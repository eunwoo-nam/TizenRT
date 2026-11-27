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
 * pm/pm_timer.c
 *
 * POSIX timers that wake the board from the PM sleep.  pm_timer_create()
 * creates a POSIX timer and registers it with the PM, and the timer is then
 * used with the usual timer_settime() and timer_gettime().  pm_idle() takes
 * the remaining time of each registered timer from timer_gettime(), so the
 * POSIX timer code is not changed for the PM.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <tinyara/config.h>

#include <errno.h>
#include <time.h>

#include <tinyara/clock.h>
#include <tinyara/irq.h>
#include <tinyara/kmalloc.h>
#include <tinyara/list.h>
#include <tinyara/pm/pm.h>

#include "pm.h"

/****************************************************************************
 * Private Types
 ****************************************************************************/

/* The registration of a POSIX timer as a PM wake-up source */

struct pm_timer_s {
	struct list_node node;	/* Node in g_pm_timerlist */
	timer_t timerid;	/* The registered POSIX timer */
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* The registered POSIX timers, protected by the critical section */

static struct list_node g_pm_timerlist = LIST_INITIAL_VALUE(g_pm_timerlist);

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/****************************************************************************
 * Name: __pm_timer_find
 *
 * Description:
 *   Find the registration of a POSIX timer.
 *
 * Assumptions:
 *   Called inside the critical section.
 *
 ****************************************************************************/

static FAR struct pm_timer_s *__pm_timer_find(timer_t timerid)
{
	FAR struct pm_timer_s *curr;

	list_for_every_entry(&g_pm_timerlist, curr, struct pm_timer_s, node) {
		if (curr->timerid == timerid) {
			return curr;
		}
	}

	return NULL;
}

/****************************************************************************
 * Name: __pm_timer_prune
 *
 * Description:
 *   Free the registrations whose timer was deleted without
 *   pm_timer_delete(), for example by timer_deleteall() when the owner
 *   exited.  timer_gettime() fails for such a timer, and pm_timer_getdelay()
 *   skips it until it is freed here.
 *
 * Assumptions:
 *   Called from a task, outside the critical section.
 *
 ****************************************************************************/

static void __pm_timer_prune(void)
{
	FAR struct pm_timer_s *curr;
	FAR struct pm_timer_s *next;
	struct list_node stale;
	struct itimerspec its;
	irqstate_t flags;
	int errcode;

	list_initialize(&stale);

	/* timer_gettime() sets errno for a deleted timer; keep the caller's */

	errcode = get_errno();

	flags = enter_critical_section();

	list_for_every_entry_safe(&g_pm_timerlist, curr, next, struct pm_timer_s, node) {
		if (timer_gettime(curr->timerid, &its) < 0) {
			list_delete(&curr->node);
			list_add_tail(&stale, &curr->node);
		}
	}

	leave_critical_section(flags);

	set_errno(errcode);

	list_for_every_entry_safe(&stale, curr, next, struct pm_timer_s, node) {
		list_delete(&curr->node);
		kmm_free(curr);
	}
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: pm_timer_create
 *
 * Description:
 *   Create a POSIX timer that wakes the board from the PM sleep.  See
 *   include/tinyara/pm/pm.h.
 *
 ****************************************************************************/

int pm_timer_create(clockid_t clockid, FAR struct sigevent *evp, FAR timer_t *timerid)
{
	FAR struct pm_timer_s *pmtimer;
	irqstate_t flags;
	timer_t id;

	if (timerid == NULL) {
		set_errno(EINVAL);
		return ERROR;
	}

	__pm_timer_prune();

	pmtimer = (FAR struct pm_timer_s *)kmm_zalloc(sizeof(struct pm_timer_s));
	if (pmtimer == NULL) {
		set_errno(ENOMEM);
		return ERROR;
	}

	/* timer_create() sets errno on failure */

	if (timer_create(clockid, evp, &id) < 0) {
		kmm_free(pmtimer);
		return ERROR;
	}

	pmtimer->timerid = id;

	flags = enter_critical_section();
	list_add_tail(&g_pm_timerlist, &pmtimer->node);
	leave_critical_section(flags);

	*timerid = id;
	return OK;
}

/****************************************************************************
 * Name: pm_timer_delete
 *
 * Description:
 *   Delete a POSIX timer created by pm_timer_create().  See
 *   include/tinyara/pm/pm.h.
 *
 ****************************************************************************/

int pm_timer_delete(timer_t timerid)
{
	FAR struct pm_timer_s *pmtimer;
	irqstate_t flags;

	flags = enter_critical_section();

	pmtimer = __pm_timer_find(timerid);
	if (pmtimer != NULL) {
		list_delete(&pmtimer->node);
	}

	leave_critical_section(flags);

	if (pmtimer == NULL) {
		set_errno(EINVAL);
		return ERROR;
	}

	kmm_free(pmtimer);

	/* timer_delete() sets errno on failure */

	return timer_delete(timerid);
}

/****************************************************************************
 * Name: pm_timer_getdelay
 *
 * Description:
 *   Return the delay until the earliest registered POSIX timer expires.
 *   See pm/pm.h.
 *
 ****************************************************************************/

clock_t pm_timer_getdelay(void)
{
	FAR struct pm_timer_s *curr;
	struct itimerspec its;
	irqstate_t flags;
	clock_t ticks;
	clock_t ret = 0;

	/* The critical section also keeps the timers alive while they are read:
	 * timer_delete() cancels the watchdog of a timer, which takes the
	 * critical section, before it frees the timer.
	 */

	flags = enter_critical_section();

	list_for_every_entry(&g_pm_timerlist, curr, struct pm_timer_s, node) {
		/* Skip a deleted or disarmed timer */

		if (timer_gettime(curr->timerid, &its) < 0 ||
		    (its.it_value.tv_sec == 0 && its.it_value.tv_nsec == 0)) {
			continue;
		}

		ticks = clock_time2ticks(&its.it_value);
		if (ticks < 1) {
			ticks = 1;
		}

		if (ret == 0 || ticks < ret) {
			ret = ticks;
		}
	}

	leave_critical_section(flags);
	return ret;
}
