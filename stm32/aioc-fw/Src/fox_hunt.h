#ifndef FOX_HUNT_H_
#define FOX_HUNT_H_

#define FOXHUNT_MAX_CHARS       16  /* Maximum amount of characters in the ID */
#define FOXHUNT_MAX_TIMINGS     (FOXHUNT_MAX_CHARS * 12 + 1) /* Longest character (6 marks and the gaps after them) plus the delay at the start */

void FoxHunt_Init(void);
void FoxHunt_Tick(void);

#endif /* FOX_HUNT_H_ */
