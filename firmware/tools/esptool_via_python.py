Import("env")

python = env.subst("$PYTHONEXE")
esptool = f'"{python}" -m esptool' if " " in python else f"{python} -m esptool"

env.Replace(
    OBJCOPY=esptool,
    UPLOADER=esptool,
    ERASETOOL=esptool,
)
