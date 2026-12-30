/* Minimal stand-ins so game.c builds with a native compiler */
#ifndef HOST_DOS_H
#define HOST_DOS_H
union REGS { struct { unsigned int eax, ebx, ecx, edx; } x; };
int int386(int, union REGS *, union REGS *);
int inp(int);
int kbhit(void);
int getch(void);
#endif
