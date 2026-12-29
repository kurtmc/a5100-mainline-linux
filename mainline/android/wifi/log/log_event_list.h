#pragma once
typedef void *android_log_context;
#define LOG_ID_SECURITY 6
#define create_android_logger(tag) NULL
#define android_log_write_string8(context, text) ((void)(context), (void)(text))
#define android_log_write_list(context, id) ((void)(context))
#define android_log_destroy(context) ((void)(context))
