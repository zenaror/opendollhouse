#pragma once

namespace odh_host {
template<class Pixel>
void paint_tutorial_arrow(int center, int anchor_y, Pixel pixel) {
    for (int row = 0; row < 22; ++row) {
        const int half = row < 10 ? 4 : (21 - row) * 10 / 11;
        for (int dx = -half; dx <= half; ++dx)
            pixel(center + dx,anchor_y - 32 + row,row == 0 || dx == -half || dx == half);
    }
}
}
