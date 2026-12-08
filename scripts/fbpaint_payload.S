// zimage64 payload for Lotus S3 bring-up (runs before the kernel, MMU off).
// Fills the 3 LK framebuffers (0xff370000, stride 2944, 1280 rows, 0x398000 each)
// with red / green / white so the visible colour tells which buffer LK scans out.
.text
.global _start
_start:
	ldr	x1, =0xff370000
	ldr	x2, =(0x398000 / 4)
	ldr	w3, =0xffff0000		// red
	mov	x4, x2
1:	str	w3, [x1], #4
	subs	x4, x4, #1
	b.ne	1b
	ldr	w3, =0xff00ff00		// green
	mov	x4, x2
2:	str	w3, [x1], #4
	subs	x4, x4, #1
	b.ne	2b
	ldr	w3, =0xffffffff		// white
	mov	x4, x2
3:	str	w3, [x1], #4
	subs	x4, x4, #1
	b.ne	3b
	dsb	sy
	ret
.ltorg
