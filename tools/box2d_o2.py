# Build Box2D for speed (-O2), everything else stays optimized for size (-Os)
Import("env")


def for_speed(env, node):
    flags = [flag for flag in env["CCFLAGS"] if flag != "-Os"] + ["-O2"]
    return env.Object(node, CCFLAGS=flags)


env.AddBuildMiddleware(for_speed, "*box2d*.c")
