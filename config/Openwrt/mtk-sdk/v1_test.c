// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdint.h>
typedef uint32_t u32;
#include "v1_control.h"
static int drained;
static int erase(u32 i) { assert(i == 9); return drained; }
int main(void)
{
	unsigned int usable = 0;
	for (u32 i=0; i<16384; i++)
		usable += v1_usable(i,16384);
	assert(usable == 16384-128*8-1);
	assert(!v1_usable(115+128,8192) && !v1_usable(8192,8192));
	struct v1_owner o = {0};
	struct v1_ticket t = {42,2,4,9,2,1,6,1};
	assert(!v1_begin(&o,1,1,1,4,8192,0));
	assert(!v1_begin(&o,0,1,1,4,8192,0x4444));
	assert(v1_begin(&o,0,1,1,4,8192,0));
#define OK v1_accept(&o,&t,o.epoch,4,9,2,0,1,1)
	assert(OK);
	for (u32 f=1; f; f<<=1)
		assert(!v1_accept(&o,&t,2,4,9,2,f,1,1));
	assert(!v1_accept(&o,&t,2,4,9,2,0,0,1));
	assert(!v1_accept(&o,&t,2,4,9,2,0,1,0));
	assert(!v1_accept(&o,&t,2,4,9,3,0,1,1));
	assert(!v1_revoke(&o,&t,43,2,erase) && OK);
	o.ready=0;
	assert(!OK);
	assert(v1_begin(&o,0,1,1,4,8192,0) && !OK);
	t.epoch=4;
	assert(!v1_revoke(&o,&t,42,2,erase) && OK);
	drained=1;
	assert(v1_revoke(&o,&t,42,4,erase) && !OK);
	t.live=1;
	drained=0;
	assert(!v1_revoke(&o,&t,42,4,erase) && !OK);
	assert(!v1_begin(&o,0,1,1,4,8192,0));
}
