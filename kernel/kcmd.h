#ifndef KERNEL_KCMD_H
#define KERNEL_KCMD_H

#include <stddef.h>
#include <stdint.h>

/* Выполняет команду ядра, форматируя вывод в out (NUL-terminated).
   Возвращает длину вывода, -1 если команда не распознана, -2 если занято
   (одновременно выполняется другая команда). Вызывается из SYS_KCMD.

   Команда выполняется в контексте консольного shell, но с uid/gid
   запросившей задачи: права проверяются по вызывающему. */
int kernel_run_command(const char* cmd, char* out, size_t cap);

/* Мост к консольному shell (вызывается из главного цикла ядра):
   - kernel_kcmd_take(): есть ли отложенная команда (копирует её в cmd и
     возвращает её generation в *gen_out);
   - kernel_kcmd_req_uid()/req_gid(): uid/gid задачи-источника запроса;
   - kernel_kcmd_resp()/cap(): буфер для захвата вывода;
   - kernel_kcmd_reply(): ответ готов (принимается только для актуальной
     generation, устаревший ответ после таймаута игнорируется). */
int      kernel_kcmd_take(char* cmd, size_t cap, uint32_t* gen_out);
uint16_t kernel_kcmd_req_uid(void);
uint16_t kernel_kcmd_req_gid(void);
char*    kernel_kcmd_resp(void);
size_t   kernel_kcmd_resp_cap(void);
void     kernel_kcmd_reply(uint32_t gen, size_t len);
/* Команда не распознана ядром — user-space должен попробовать exec. */
void     kernel_kcmd_reply_notfound(uint32_t gen);

#endif
