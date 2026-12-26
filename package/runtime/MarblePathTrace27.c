#include <stdint.h>
#include <sys/proc.h>

/* Compatibility binding for the prelink patch that calls native_marble_path_trace.
 * Content matches 82d4117d:package/ios27-runtime/MarblePathTrace27.c. */
void native_marble_path_trace(proc_t process, unsigned code, int error,
    const uint64_t *arguments, const int32_t *results);
void native_marble_path_trace(proc_t process, unsigned code, int error,
    const uint64_t *arguments, const int32_t *results)
{
    (void)process; (void)code; (void)error; (void)arguments; (void)results;
}