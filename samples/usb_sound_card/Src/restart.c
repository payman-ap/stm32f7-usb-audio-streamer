#include "restart.h"

#include "stm32f7xx_hal.h"

#define MAGIC 0x52535431U

/* Survives a reset, but not a loss of power. In ITCM, because a value in cached memory could
 * be lost before it is written. */
static struct
{
  uint32_t magic;
  restart_t info;
} kept __attribute__((section(".itcm")));

restart_t last_restart;

void restart_init(void)
{
  const uint32_t flags = RCC->CSR;
  RCC->CSR |= RCC_CSR_RMVF;
  if ((kept.magic != MAGIC) || ((flags & RCC_CSR_PORRSTF) != 0U))
  {
    kept.magic = MAGIC;
    kept.info = (restart_t){0};
  }
  if ((flags & RCC_CSR_IWDGRSTF) != 0U)
  {
    kept.info.reason = RESTART_WATCHDOG;
    kept.info.count++;
  }
  last_restart = kept.info;
  kept.info.reason = RESTART_NONE;
}

static void restart(restart_reason_t reason, uint32_t address)
{
  kept.info.reason = reason;
  kept.info.count++;
  kept.info.address = address;
  kept.info.status = SCB->CFSR;
  NVIC_SystemReset();
}

void restart_error(void)
{
  __disable_irq();
  /* Wait for about a second: something may need time to recover */
  for (volatile uint32_t i = 0; i < 20000000U; i++)
  {
  }
  restart(RESTART_ERROR, 0);
  while (1)
  {
  }
}

/* frame: registers that the processor saved: r0 to r3, r12, lr, pc, xpsr
 * (PM0253, section 2.5.7) */
__attribute__((used)) static void on_fault(const uint32_t *frame)
{
  restart(RESTART_FAULT, frame[6]);
}

/* The other faults are not enabled and arrive here too */
__attribute__((naked)) void HardFault_Handler(void)
{
  __asm volatile("tst lr, #4 \n"
                 "ite eq \n"
                 "mrseq r0, msp \n"
                 "mrsne r0, psp \n"
                 "b on_fault \n");
}

/* RM0385, section 27.3: independent watchdog. Its clock is 32 kHz, but may be 17 to 47 kHz. */
void restart_watchdog_start(void)
{
  __HAL_DBGMCU_FREEZE_IWDG(); /* not while a debugger has stopped the processor */
  IWDG->KR = 0xCCCCU; /* start */
  IWDG->KR = 0x5555U; /* allow changes */
  IWDG->PR = 4U;      /* divide by 64 */
  IWDG->RLR = 2570U;  /* 5 s at 32 kHz */
  while (IWDG->SR != 0U)
  {
  }
  IWDG->KR = 0xAAAAU;
}

void restart_alive(bool audio_runs)
{
  if (audio_runs)
  {
    IWDG->KR = 0xAAAAU;
  }
}
