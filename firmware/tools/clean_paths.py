import os
Import("env")
home = os.path.expanduser("~")
for p in (home.replace("\\", "/"), home.replace("\\", "\\\\")):
    env.Append(CCFLAGS=['"-ffile-prefix-map=%s=."' % p])
