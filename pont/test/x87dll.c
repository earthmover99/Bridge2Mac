// x87dll.c : des fonctions en x87 pour x87test.c. chacune prend n valeurs et en
// rend n
#define X __declspec(dllexport) __attribute__((noinline))

X	float leaf(float a, float b)
{
	return a * 0.75f + b * b * 0.05f - 0.125f;
}

X	double deep(double a, double b, double c)
{
	return ((a + b) * (b + c) - (a - c) * (c + 1.5)) /
		((a * a + 1.0) * (b * b + 2.0));
}

X	void t_filter(const float *in, float *out, int n)
{
	static float	z1, z2;
	z1 = z2 = 0;
	for (int i = 0; i < n; i++)
	{
		float	h = in[i] - 1.2f * z1 - 0.5f * z2;
		out[i] = h + 0.3f * z1;
		z2 = z1;
		z1 = h;
	}
}

X	void t_clip(const float *in, float *out, int n)
{
	for (int i = 0; i < n; i++)
	{
		float	v = in[i];
		if (v > 1.0f)
			v = 1.0f;
		else if (v < -1.0f)
			v = -1.0f;
		if (v == 0.25f)
			v = 9.0f;
		out[i] = v;
	}
}

X	void t_int(const float *in, float *out, int n)
{
	for (int i = 0; i < n; i++)
	{
		int	k;
		__asm__("fistpl %0" : "=m"(k) : "t"(in[i] * 7.3f) : "st");
		out[i] = (float)(k * 3) - in[i];
	}
}

X	void t_calls(const float *in, float *out, int n)
{
	double	keep = 0.5;
	for (int i = 0; i < n; i++)
	{
		keep = keep * 0.5 + leaf(in[i], (float)keep);
		out[i] = (float)(keep - leaf((float)keep, in[i]));
	}
}

X	void t_deep(const float *in, float *out, int n)
{
	for (int i = 2; i < n; i++)
		out[i] = (float)deep(in[i], in[i - 1], in[i - 2]);
	out[0] = out[1] = 0;
}

X	void t_misc(const float *in, float *out, int n)
{
	for (int i = 0; i < n; i++)
	{
		double	v = in[i], s, r;
		__asm__("fsin" : "=t"(s) : "0"(v));
		__asm__("fsqrt" : "=t"(r) : "0"(v < 0 ? -v : v));
		out[i] = (float)(s * 0.5 + r - (v < 0 ? v : -v));
	}
}

X	void t_switch(const float *in, float *out, int n)
{
	for (int i = 0; i < n; i++)
	{
		float	v = in[i];
		switch (i % 7)
		{
			case 0:
				v *= 2.5f;
				break;
			case 1:
				v += 3.1f;
				break;
			case 2:
				v = 1.0f / (v * v + 1.0f);
				break;
			case 3:
				v = -v;
				break;
			case 4:
				v -= 0.7f;
				break;
			case 5:
				v = v * v * v;
				break;
			default:
				v = 0.1f;
		}
		out[i] = v;
	}
}

// des fonctions qui changent le mode de calcul avant de revenir
X	int mode_get(void)
{
	unsigned short	c;
	__asm__			volatile("fnstcw %0" : "=m"(c));
	return c;
}

X	void mode_set(int m)
{
	unsigned short	c = (unsigned short)m;
	__asm__			volatile("fldcw %0" ::"m"(c));
}

X	void t_mode(const float *in, float *out, int n)
{
	static const int	m[] = {0x37F, 0xC7F, 0x27F, 0xF7F};
	int					old = mode_get();
	double				z = 0.3;
	for (int i = 0; i < n; i++)
	{
		z = z * 0.7 + in[i] / 3.1;
		if (i % 97 == 5)
			mode_set(m[i / 97 % 4]);
		out[i] = (float)(z / 1.7 + in[i] * 0.1);
		if (i % 97 == 60)
			mode_set(old);
	}
	mode_set(old);
}

// la meme forme que _ftol2_sse et _CIpow de microsoft, x87.h les reconnait a
// leurs premiers octets.
// ca renvoie ce double, ou pi avec les 64 bits du x87
int		lib_flag = 1;
double	lib_value = 1.2345678901234567;
__asm__(
	".text\n .p2align 4\n"
	"_lib_ftol: cmpl $0,_lib_flag\n .byte 0x74,19, 0x55,0x8B,0xEC,0x83,0xEC,0x08,0x83,0xE4,0xF8,0xDD,0x1C,0x24,0xF2,0x0F,0x2C,0x04,0x24,0xC9,0xC3\n ud2\n .p2align 4\n"
	"_lib_pow: cmpl $0,_lib_flag\n .byte 0x74,10, 0x83,0xEC,0x08,0x0F,0xAE,0x5C,0x24,0x04, 0xEB,14\n"	// je 1f; sub, stmxcsr; jmp 2f
	"1: .byte 0x83,0xEC,0x14,0xD9,0xC9,0xDD,0x1C,0x24,0xDD,0x54,0x24,0x08, 0x0F,0x0B\n"
	"2: add $8,%esp\n sub $16,%esp\n fstpl (%esp)\n fstpl 8(%esp)\n testb $1,6(%esp)\n jz 3f\n"
	" fldpi\n jmp 4f\n3: fldl _lib_value\n4: add $16,%esp\n ret\n .p2align 8\n .space 256,0xCC\n");

static inline double	lib_pow(double x, double y)
{
	double	r;
	__asm__("call _lib_pow" : "=t"(r) : "0"(y), "u"(x) : "st(1)", "cc");
	return r;
}

static inline int	lib_ftol(double x)
{
	int	r;
	__asm__("call _lib_ftol" : "=a"(r) : "t"(x) : "st", "edx", "ecx", "cc");
	return r;
}

// p - rest fait pas 0 qd p a plus de bits quun double
X	void t_lib(const float *in, float *out, int n)
{
	static const float	base = 3.7f;
	double				keep = 0.4;
	for (int i = 0; i < n; i++)
	{
		float			e = in[i] * 0.37f;
		double			p = lib_pow(base, e);
		volatile double	rest = p;
		keep = keep * 0.5 + p * in[i] / 48000.0;
		out[i] = (float)(keep * 3.3) + (float)lib_ftol(rest * 1000.0) * 0.01f +
			(float)((p - rest) * 1e17);
	}
}

// des floats rentrent, un double ressort : faut pas le couper en float
X	void t_type(const float *in, float *out, int n)
{
	static const volatile float	base = 3.7f, one = 1;
	for (int i = 0; i < n; i++)
		out[i] = (float)((lib_pow(base, one) - 1.2345f) * in[i]);
}

X	void t_tiny(const float *in, float *out, int n)
{
	static float	z;
	z = 1;
	for (int i = 0; i < n; i++)
	{
		z = i % 300 ? z * 0.7f : in[i];
		out[i] = z * 1e-20f;
	}
}

// on regarde le resultat de la comparaison quapres un saut qui se sert des
// anciens flags
X	void t_flags(const float *in, float *out, int n)
{
	for (int i = 0; i < n; i++)
	{
		int		r;
		float	v = in[i], w = out[i] = v * 0.3f;
		__asm__(
			"cmpl $2,%1\n flds %2\n fcomps %3\n fnstsw %%ax\n je 1f\n testb $0x44,%%ah\n jnp 2f\n movl $5,%%eax\n jmp 3f\n1: testb $0x41,%%ah\n jne 2f\n movl $6,%%eax\n jmp 3f\n2: movl $7,%%eax\n3:"
			: "=&a"(r)
			: "r"(i % 3), "m"(v), "m"(w)
			: "cc");
		out[i] = w * (float)r;
	}
}

// les plugins trouvent leurs fonctions avec des tables de pointeurs (fonctions
// virtuelles)
__declspec(dllexport) void *table[] = {(void *)t_filter, (void *)t_clip,
	(void *)t_int, (void *)t_calls, (void *)t_deep, (void *)t_misc,
	(void *)t_switch, (void *)t_mode, (void *)t_lib, (void *)t_tiny,
	(void *)t_flags, (void *)t_type};
