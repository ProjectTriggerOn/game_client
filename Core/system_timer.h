
#ifndef SYSTEM_TIMER_H_
#define SYSTEM_TIMER_H_


void SystemTimer_Initialize(void);

void SystemTimer_Reset(void);

void SystemTimer_Start(void);

void SystemTimer_Stop(void);

// Advance the timer by 0.1 s while stopped.
void SystemTimer_Advance(void);

// Seconds since the base time; does not advance while stopped.
double SystemTimer_GetTime(void);

// Absolute time in seconds, unaffected by the stopped state.
double SystemTimer_GetAbsoluteTime(void);

double SystemTimer_GetElapsedTime(void);

bool SystemTimer_IsStoped(void);

// Pin the current thread to the lowest-numbered processor the process may use.
void LimitThreadAffinityToCurrentProc(void);

#endif // SYSTEM_TIMER_H_
