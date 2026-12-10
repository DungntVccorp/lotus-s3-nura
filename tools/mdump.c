/* mdump: freestanding aarch64 Linux tool: mdump <hexaddr> <count-words>
 * mmaps /dev/mem and prints 32-bit words. No libc. */
typedef unsigned long u64; typedef unsigned int u32;
static long sys(long n, long a, long b, long c, long d, long e, long f) {
	register long x8 asm("x8") = n, x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c,
		x3 asm("x3") = d, x4 asm("x4") = e, x5 asm("x5") = f;
	asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
	return x0;
}
static u64 hex(const char *s) { u64 v = 0; if (s[0]=='0' && (s[1]=='x'||s[1]=='X')) s += 2;
	for (; *s; s++) { int c = *s; v = v*16 + (c<='9' ? c-'0' : (c|32)-'a'+10); } return v; }
static void out(const char *s, int n) { sys(64, 1, (long)s, n, 0, 0, 0); }
static void puthex(u64 v, int digits, char end) { char b[20]; int i;
	for (i = digits-1; i >= 0; i--) { b[i] = "0123456789abcdef"[v & 15]; v >>= 4; } b[digits] = end; out(b, digits+1); }
void main2(long *sp) {
	int argc = sp[0]; char **argv = (char **)(sp + 1);
	u64 addr, n, base, off, i; long fd, m;
	if (argc < 3) { out("usage: mdump addr words\n", 24); sys(93, 1, 0,0,0,0,0); }
	addr = hex(argv[1]); n = hex(argv[2]);
	fd = sys(56, -100, (long)"/dev/mem", 0x101002 /* O_RDWR|O_SYNC */, 0, 0, 0);
	if (fd < 0) { out("open fail\n", 10); sys(93, 2, 0,0,0,0,0); }
	base = addr & ~0xfffUL; off = addr - base;
	m = sys(222, 0, (off + n*4 + 0xfff) & ~0xfffUL, 3, 1, fd, base);
	if (m < 0 && m > -4096) { out("mmap fail\n", 10); sys(93, 3, 0,0,0,0,0); }
	for (i = 0; i < n; i++) {
		volatile u32 *p = (volatile u32 *)(m + off + i*4);
		puthex(addr + i*4, 8, ':'); out(" ", 1); puthex(*p, 8, '\n');
	}
	sys(93, 0, 0,0,0,0,0);
}
asm(".globl _start\n_start:\n mov x0, sp\n bl main2\n");
