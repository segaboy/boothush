/* SPDX-License-Identifier: GPL-2.0-only
 * Based on WinQuake/pr_exec.c and pr_edict.c, Copyright (C) 1996-1997
 * Id Software, Inc. See UPSTREAM.md for revision and changes.
 * Bounded ARM port of PR_LoadProgs / PR_ExecuteProgram for two independent
 * leaf functions. No native pointers, strings, edicts or builtins in code.
 */
#include "play_sim.h"

#define PROGRAM ((const uint32_t *)0x50000)
#define PROGS_SIZE (*(const uint32_t *)0x4fffc)
#define TRUE_F 0x3f800000u

enum { OP_DONE=0, OP_STORE_F=31, OP_RETURN=43, OP_IF=49, OP_IFNOT=50, OP_GOTO=61 };
static uint32_t globals[40];
static int entry[4];
static const volatile uint32_t *statements;

/* Expose invocation, statement and last-return counts independently of HUD. */
__attribute__((section(".vmstats"))) volatile uint32_t vmstats[4];

static int table(unsigned field, unsigned stride, unsigned cap)
{
    unsigned pos=PROGRAM[field], count=PROGRAM[field+1];
    return pos>=60 && !(pos&3u) && pos<=PROGS_SIZE && count<=cap &&
           stride*count<=PROGS_SIZE-pos;
}

static int signed16(unsigned word)
{
    unsigned v=word&65535u;
    return v<32768 ? (int)v : (int)v-65536;
}

static int valid_statement(int pc, int start, int end)
{
    uint32_t first=statements[2*pc], second=statements[2*pc+1];
    unsigned op=first&65535, a=first>>16, b=second&65535;
    if (second>>16) return 0;
    if (op==OP_DONE || op==OP_RETURN) return a<=37 && !b;
    if (pc+1>=end) return 0;
    if (op==OP_STORE_F) return a<40 && b>=35 && b<=37;
    int delta;
    if (op==OP_GOTO && !b) delta=signed16(a);
    else if ((op==OP_IF || op==OP_IFNOT) && a<40) delta=signed16(b);
    else return 0;
    return pc+delta>=start && pc+delta<end;
}

int load_progs(void)
{
    if (PROGS_SIZE<60 || PROGS_SIZE>4096 || PROGRAM[0]!=6 || PROGRAM[1]!=0x5449 ||
        !table(2,8,128) || PROGRAM[3]<3 || !table(4,8,0) || !table(6,8,0) ||
        !table(8,36,3) || PROGRAM[9]!=3 || !table(10,1,512) || !PROGRAM[11] ||
        !table(12,4,40) || PROGRAM[13]!=40 || PROGRAM[14]) return 13;
    statements=PROGRAM+(PROGRAM[2]>>2);
    const uint32_t *functions=PROGRAM+(PROGRAM[8]>>2);
    const uint32_t *data=PROGRAM+(PROGRAM[12]>>2);
    if (statements[0] || statements[1] || data[0] || data[34]!=TRUE_F) return 13;
    for (int i=0; i<40; ++i) globals[i]=data[i];
    for (int i=1; i<=2; ++i) {
        const uint32_t *f=functions+i*9;
        if (!f[0] || f[0]>=PROGRAM[3] || f[1]!=28 || f[2] || f[6] ||
            f[4]>=PROGRAM[11] || f[5]>=PROGRAM[11]) return 14;
        entry[i]=(int)f[0];
    }
    entry[3]=(int)PROGRAM[3];
    if (entry[1]!=1 || entry[2]<=entry[1]) return 14;
    for (int i=1; i<=2; ++i)
        for (int pc=entry[i]; pc<entry[i+1]; ++pc)
            if (!valid_statement(pc,entry[i],entry[i+1])) return 15;
    return 0;
}

/* Opcodes, branch bases, binary32 bit tests and three-word returns follow
 * PR_ExecuteProgram. The ARM60 has no FPU. These opcodes need no arithmetic
 * on the floating values themselves. The validated program is immutable. */
static int execute(int fn)
{
    int pc=entry[fn];
    ++vmstats[fn-1];
    for (int budget=64; budget; --budget) {
        if (pc<entry[fn] || pc>=entry[fn+1]) break;
        uint32_t first=statements[2*pc], second=statements[2*pc+1];
        unsigned op=first&65535, a=first>>16, b=second&65535;
        ++vmstats[2];
        if (op==OP_DONE || op==OP_RETURN) {
            for (int i=0; i<3; ++i) globals[1+i]=globals[a+i];
            int answer=(!!globals[1]) | ((!!globals[2])<<1) | ((!!globals[3])<<2);
            vmstats[3]=(unsigned)answer;
            return answer;
        }
        if (op==OP_STORE_F) globals[b]=globals[a];
        else if (op==OP_GOTO) { pc+=signed16(a); continue; }
        else if ((op==OP_IF && globals[a]) || (op==OP_IFNOT && !globals[a])) {
            pc+=signed16(b);
            continue;
        }
        ++pc;
    }
    map_error=16;
    return 0;
}

int interaction(const PlayState *s, int touch, int tile)
{
    globals[28]=s->key ? TRUE_F : 0;
    globals[29]=s->door ? TRUE_F : 0;
    globals[30]=s->kills ? TRUE_F : 0;
#ifdef TIDEWORKS_CAMPAIGN
    if (s->stage && s->circuits!=3) globals[30]=0;
#endif
    globals[31]=touch ? TRUE_F : 0;
    globals[32]=tile==4 ? TRUE_F : 0;
    globals[33]=tile==5 ? TRUE_F : 0;
    return execute(tile ? 2 : 1);
}
