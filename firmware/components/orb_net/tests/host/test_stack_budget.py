"""Keep the measured net stack margin and its flash-safe allocation policy."""

import os
import re
import shlex
import subprocess
import tempfile
from pathlib import Path

component = Path(__file__).resolve().parents[2]
source = (component / "orb_net.c").read_text()
definitions = "\n".join(re.findall(r"^#define NET_(?:CORE|PRIORITY|STACK)\b[^\n]*", source, re.M))
creation = re.search(r"xTaskCreatePinnedToCore\(net_task,[^)]*\)", source).group()
# The allocation API is intentional: net writes NVS and may restore Wi-Fi
# credentials. A PSRAM stack would reintroduce the cache-off crash class.
fixture = (
    r"""
#include <assert.h>
#include <stddef.h>
#include <string.h>
"""
    + definitions
    + r"""
static void net_task(void *arg) {(void)arg;}
static int xTaskCreatePinnedToCore(void (*task)(void *),const char *name,
    unsigned stack,void *arg,unsigned priority,void *handle,int core) {
    assert(task == net_task && !strcmp(name,"net") && !arg && !handle);
    assert(priority == 4 && core == 0);
    /* Supplied board high-water usage is 976 B. Reserve at least twice that
     * and keep the 1 KiB recovery; new deep paths need a fresh board capture. */
    assert(stack >= 2 * 976 && stack <= 3072);
    return 1;
}
int main(void) {assert(
"""
    + creation
    + r"""
    == 1);}
"""
)
with tempfile.TemporaryDirectory(prefix="orb-net-stack-") as temporary:
    path = Path(temporary) / "stack.c"
    path.write_text(fixture)
    binary = path.with_suffix("")
    subprocess.run(
        [
            *shlex.split(os.environ.get("CC", "clang")),
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            str(path),
            "-o",
            str(binary),
        ],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
print("net stack: measured safety margin, internal allocation and 1 KiB recovery passed")
