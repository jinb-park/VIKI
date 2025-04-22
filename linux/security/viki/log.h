#ifndef _SECURITY_VIKI_LOG_H
#define _SECURITY_VIKI_LOG_H

#if 1
#define viki_log_info(...) pr_info(__VA_ARGS__)
#define viki_log_err(...) pr_err(__VA_ARGS__)
#else
#define viki_log_info(...)
#define viki_log_err(...)
#endif

#endif