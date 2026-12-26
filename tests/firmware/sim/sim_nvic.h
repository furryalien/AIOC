/* Included by core_cm4.h through its CMSIS_NVIC_VIRTUAL hook, so interrupt controller calls reach
 * the simulation rather than the core registers at 0xE000E000. */
void sim_nvic_enable(int irqn);
void sim_nvic_disable(int irqn);
void sim_nvic_priority(int irqn, uint32_t priority);

#define NVIC_SetPriorityGrouping(g)     ((void) (g))
#define NVIC_GetPriorityGrouping()      0U
#define NVIC_EnableIRQ(irqn)            sim_nvic_enable(irqn)
#define NVIC_DisableIRQ(irqn)           sim_nvic_disable(irqn)
#define NVIC_SetPriority(irqn, p)       sim_nvic_priority(irqn, p)
#define NVIC_ClearPendingIRQ(irqn)      ((void) (irqn))
#define NVIC_SystemReset()              ((void) 0)
