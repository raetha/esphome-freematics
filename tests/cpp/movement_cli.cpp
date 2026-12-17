// Host harness for components/icm426xx/movement.h: reads <motion_g> then
// samples "x y z" (g), one per line, and prints "moved" or "-" for each.
#include <cstdio>

#include "movement.h"

int main() {
  float motion_g;
  if (std::scanf("%f", &motion_g) != 1)
    return 2;
  movement::Analyzer a;
  a.configure(motion_g);
  movement::Sample s;
  while (std::scanf("%f %f %f", &s.x, &s.y, &s.z) == 3)
    std::printf("%s\n", a.add(s) ? "moved" : "-");
  return 0;
}
