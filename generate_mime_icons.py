#!/usr/bin/env python3
import math
import os
import shutil
import subprocess
import cairo
from PIL import Image


def generate_app_ico(src_png: str, dst_ico: str) -> None:
    img = Image.open(src_png).convert("RGBA")
    side = max(img.width, img.height)
    square = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    offset_x = (side - img.width) // 2
    offset_y = (side - img.height) // 2
    square.paste(img, (offset_x, offset_y), img)

    ico_sizes = [
        (16, 16),
        (24, 24),
        (32, 32),
        (48, 48),
        (64, 64),
        (128, 128),
        (256, 256),
    ]
    square.save(dst_ico, format="ICO", sizes=ico_sizes)
    print(f"Generated {dst_ico}")


def draw_mix_file_icon(output_svg: str, output_png: str, output_ico: str, text_label: str) -> None:
    WIDTH, HEIGHT = 512, 512

    surface = cairo.SVGSurface(output_svg, WIDTH, HEIGHT)
    ctx = cairo.Context(surface)

    x0, y0 = 96, 40
    w, h = 320, 432
    r = 28
    fold = 110

    # Palette
    body_rgb = (111 / 255.0, 42 / 255.0, 96 / 255.0)
    fold_rgb = (158 / 255.0, 91 / 255.0, 142 / 255.0)
    shadow_rgba = (79 / 255.0, 28 / 255.0, 68 / 255.0, 0.6)

    ctx.new_path()
    ctx.move_to(x0 + r, y0)
    ctx.line_to(x0 + w - fold, y0)
    ctx.line_to(x0 + w, y0 + fold)
    ctx.line_to(x0 + w, y0 + h - r)
    ctx.arc(x0 + w - r, y0 + h - r, r, 0, math.pi / 2)
    ctx.line_to(x0 + r, y0 + h)
    ctx.arc(x0 + r, y0 + h - r, r, math.pi / 2, math.pi)
    ctx.line_to(x0, y0 + r)
    ctx.arc(x0 + r, y0 + r, r, math.pi, 3 * math.pi / 2)
    ctx.close_path()

    ctx.set_source_rgb(*body_rgb)
    ctx.fill()

    # Fold
    ctx.save()
    ctx.new_path()
    ctx.move_to(x0 + w - fold, y0 + fold)
    ctx.line_to(x0 + w - fold + 45, y0 + fold + 45)
    ctx.line_to(x0 + w - fold + 45, y0 + fold)
    ctx.close_path()
    ctx.set_source_rgba(*shadow_rgba)
    ctx.fill()
    ctx.restore()

    ctx.new_path()
    ctx.move_to(x0 + w - fold, y0)
    ctx.line_to(x0 + w, y0 + fold)
    ctx.line_to(x0 + w - fold + r / 2, y0 + fold)
    ctx.arc(x0 + w - fold + r / 2, y0 + fold - r / 2, r / 2, math.pi / 2, math.pi)
    ctx.close_path()
    ctx.set_source_rgb(*fold_rgb)
    ctx.fill()

    # Icon artwork
    cx, cy = 256, 215
    bw, bh = 148, 98
    br = 16
    bx0 = cx - bw / 2
    by0 = cy - bh / 2

    ctx.save()
    ctx.set_source_rgb(1.0, 1.0, 1.0)
    ctx.new_sub_path()
    ctx.arc(bx0 + bw - br, by0 + br, br, -math.pi / 2, 0)
    ctx.arc(bx0 + bw - br, by0 + bh - br, br, 0, math.pi / 2)
    ctx.arc(bx0 + br, by0 + bh - br, br, math.pi / 2, math.pi)
    ctx.arc(bx0 + br, by0 + br, br, math.pi, 3 * math.pi / 2)
    ctx.close_path()
    ctx.fill()

    ctx.set_source_rgb(*body_rgb)
    ctx.rectangle(bx0 + 12, by0 + 14, 58, 34)
    ctx.fill()
    ctx.rectangle(bx0 + 78, by0 + 14, 58, 34)
    ctx.fill()
    for i in range(4):
        ctx.rectangle(bx0 + 12 + i * 32, by0 + 56, 26, 26)
        ctx.fill()
    ctx.restore()

    ctx.save()
    ctx.set_source_rgb(1.0, 1.0, 1.0)
    ctx.select_font_face("DejaVu Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
    ctx.set_font_size(68)
    extents = ctx.text_extents(text_label)
    tx = 256 - (extents.width / 2 + extents.x_bearing)
    ty = 370
    ctx.move_to(tx, ty)
    ctx.show_text(text_label)
    ctx.restore()

    surface.finish()

    subprocess.run(
        ["rsvg-convert", "-w", "512", "-h", "512", output_svg, "-o", output_png],
        check=True,
    )

    img = Image.open(output_png)
    ico_sizes = [
        (16, 16),
        (24, 24),
        (32, 32),
        (48, 48),
        (64, 64),
        (128, 128),
        (256, 256),
    ]
    img.save(output_ico, format="ICO", sizes=ico_sizes)
    print(f"Generated {output_svg}, {output_png}, {output_ico}")


if __name__ == "__main__":
    dest_dir = os.path.dirname(os.path.abspath(__file__))
    os.makedirs(f"{dest_dir}/mimetypes", exist_ok=True)
    os.makedirs(f"{dest_dir}/icons", exist_ok=True)

    generate_app_ico(f"{dest_dir}/icon-mix.png", f"{dest_dir}/icon-mix.ico")

    svg_path = f"{dest_dir}/mimetypes/application-x-now2mix-project.svg"
    png_path = f"{dest_dir}/mimetypes/application-x-now2mix-project.png"
    ico_path = f"{dest_dir}/mimetypes/application-x-now2mix-project.ico"
    draw_mix_file_icon(svg_path, png_path, ico_path, "mix")

    shutil.copyfile(svg_path, f"{dest_dir}/icons/n2mix.svg")
    shutil.copyfile(png_path, f"{dest_dir}/icons/n2mix.png")
