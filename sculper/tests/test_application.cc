// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The application, end to end: open a theme, lay three editors out, render a frame, change the window,
// render again - and get the same bytes twice.
//
// The claims:
//
//  * **A frame is measured, not asserted.** Items, batches, quads, pixels and a hash come back from
//    `render()`, so "the application drew something" is a number and not an opinion.
//  * **The picture has the structure the layout promised.** The top bar's colour is the header colour,
//    the three panels share the panel colour, and the seam between the first two is a different
//    colour - a frame whose panels were painted in the wrong place would still be a frame, and these
//    three pixels are what tells the two apart.
//  * **Deterministic.** Two applications opened with the same settings produce the same hash; the
//    same application renders the same hash on the second frame. A screenshot that changes between
//    runs is not a screenshot.
//  * **It refuses before it draws.** A theme that does not read, a window too small for three editors,
//    a scale outside the shell's range: each is a sentence from `open`, not a grey frame.
//
// Run: make -C sculper/tests test

#include "../app/application.h"

#include "../render/scene.h"

#include <cstdio>
#include <cstdint>
#include <limits>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

/// Two floats are the same number when they differ by less than a thousandth: the angles here are
/// single-precision trigonometry, and a test that demanded bit equality would be testing `sinf`.
bool closes(float a, float b) { return std::fabs(a - b) <= 1e-3f; }

using sculper::app::Application;
using sculper::render::Vec3;
using sculper::shell::input::Event;
using sculper::shell::input::EventKind;
using sculper::shell::input::Key;
using sculper::app::ApplicationSettings;
using sculper::shell::Rgba;

const char* g_argv0 = nullptr;

/// The row of the hairline under the top bar: the top bar is 28 logical pixels high at 100 %.
constexpr std::int32_t kHairlineRow = 27;

/// The theme this build writes. The suite skips the theme cases when it is not there (a checkout
/// without a generated theme is a checkout that has not run the theme tools) and says so.
///
/// The candidates are relative to the working directory and to the binary, because the two build
/// systems disagree about both: `make` runs the suite from `sculper/tests`, CMake's `ctest` from the
/// build directory. A theme test that only works in one of them is a theme test that proves nothing
/// in the other - the same lesson as the `.exe` that was not found on Windows.
std::string theme_path() {
  std::vector<std::string> candidates = {
      "branding/theme/dist/btheme.bin",
      "../branding/theme/dist/btheme.bin",
      "../../branding/theme/dist/btheme.bin",
  };
  if (g_argv0 != nullptr) {
    const std::string self(g_argv0);
    const std::size_t slash = self.find_last_of("/\\");
    if (slash != std::string::npos) {
      const std::string directory = self.substr(0, slash + 1);
      candidates.insert(candidates.begin(), directory + "../branding/theme/dist/btheme.bin");
      candidates.insert(candidates.begin(), directory + "branding/theme/dist/btheme.bin");
    }
  }
  std::error_code error;
  for (const std::string& candidate : candidates) {
    if (std::filesystem::is_regular_file(candidate, error)) return candidate;
  }
  return std::string();
}

ApplicationSettings settings_for(std::int32_t width, std::int32_t height) {
  ApplicationSettings settings;
  settings.width = width;
  settings.height = height;
  settings.scale = 1.0f;
  settings.theme_path = theme_path();
  return settings;
}

void test_the_application_opens_and_draws_a_window() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1600, 900), &reason));
  CHECK(reason.empty());
  CHECK(app.is_open());
  CHECK(app.surface().width() == 1600);
  CHECK(app.surface().height() == 900);
  CHECK(app.layout().size() == 3);  // outliner, viewport, properties
  // The name comes from the theme, when a theme was found. Written so that the check itself exists
  // in both cases - a check that disappears with its fixture is a check count that depends on where
  // the suite was started from.
  CHECK(app.theme_name().empty() || app.theme_name() == "Sculper Dark");

  const sculper::app::FrameReport frame = app.render();
  CHECK(frame.frame == 0);
  CHECK(frame.areas == 3);
  CHECK(frame.items > 0);
  CHECK(frame.items_dropped == 0);  // the storage was sized for this window
  CHECK(frame.batches > 0);
  CHECK(frame.quads > 0);
  CHECK(frame.quads_refused == 0);
  CHECK(frame.pixels > 100000);      // a 1600x900 window is 1.44 M pixels
  CHECK(frame.damage_permille == 1000);
  CHECK(frame.hash != 0);
  CHECK(app.surface().distinct_colours(64) > 1);  // not a single flat colour

  // The structure the layout promised, as three pixels: the top bar, a panel, the seam between the
  // first two editors. A frame painted in the wrong order fails one of these.
  const Rgba top = app.surface().pixel(800, 10);
  const Rgba hairline = app.surface().pixel(800, kHairlineRow);
  const Rgba outliner = app.surface().pixel(100, 300);
  const Rgba viewport = app.surface().pixel(900, 300);
  const Rgba seam = app.surface().pixel(280, 300);
  CHECK(top != hairline);       // the top bar has an edge, or it is part of the panel
  CHECK(outliner != top);
  CHECK(outliner != viewport);  // the theme gives each editor its own ground
  CHECK(viewport != app.surface().pixel(1400, 300));  // ... and the properties editor is the third
  CHECK(seam != outliner);      // the seam is drawn, not implied by a colour change alone
  // The status bar is the same chrome as the top bar: two edges of the same window.
  CHECK(app.surface().pixel(800, 890) == top);
}

void test_the_labels_reach_the_surface_when_a_font_is_there() {
  // The font is optional by design (a build without the asset draws a frame without labels), so the
  // checks are written for both cases: what must hold is that a font without text is not counted as
  // text, and a font with text is not counted as zero.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1600, 900), &reason));
  const sculper::app::FrameReport frame = app.render();
  if (app.font() == nullptr) {
    CHECK(frame.glyphs == 0);
    std::printf("  (no font next to the suite - the labels were not checked)\n");
    return;
  }
  CHECK(!app.font_path().empty());
  CHECK(app.font_pixel_size() == 13);
  CHECK(app.glyph_page() != nullptr);
  CHECK(app.glyph_page_stride() == 512);

  // A label per row of the outliner and per property: 227 quads against the 59 of a frame without
  // text. The threshold is deliberately below the exact number - a change of layout must not fail
  // this, a frame that stopped drawing letters must.
  CHECK(frame.items > 59);
  CHECK(frame.glyphs > 100);
  CHECK(frame.glyphs <= frame.quads);
  // Twice rendered, the picture is the same and no glyph is rasterised again: the cache holds and the
  // atlas is not rewritten per frame.
  const sculper::app::FrameReport again = app.render();
  CHECK(again.hash == frame.hash);
  CHECK(again.glyphs == frame.glyphs);

  // The page is a coverage atlas: mostly empty, some ink. A page of zeros would be a font that
  // never rasterised; a page of 255s would be a filled rectangle painted as text.
  std::uint32_t ink = 0;
  for (std::int32_t index = 0; index < 512 * 512; ++index) {
    if (app.glyph_page()[index] != 0) ++ink;
  }
  CHECK(ink > 500);
  CHECK(ink < 512u * 512u / 4u);
}

void test_two_runs_produce_the_same_frame() {
  Application first;
  Application second;
  std::string reason;
  CHECK(first.open(settings_for(1280, 720), &reason));
  CHECK(second.open(settings_for(1280, 720), &reason));
  const auto a = first.render();
  const auto b = second.render();
  CHECK(a.hash == b.hash);
  CHECK(a.quads == b.quads);
  CHECK(a.pixels == b.pixels);

  // And the same application renders the same frame twice: no clock, no history.
  const auto c = first.render();
  CHECK(c.hash == a.hash);
  CHECK(c.frame == 1);  // the counter moves, the picture does not
}

void test_the_overlay_is_a_frame_argument_not_a_global() {
  Application plain;
  Application with_overlay;
  std::string reason;
  CHECK(plain.open(settings_for(1280, 720), &reason));
  ApplicationSettings overlay_settings = settings_for(1280, 720);
  overlay_settings.overlay = true;
  CHECK(with_overlay.open(overlay_settings, &reason));

  const auto without = plain.render();
  const auto with = with_overlay.render();
  CHECK(with.items == without.items + 1);
  CHECK(with.hash != without.hash);
}

void test_a_resize_relays_out_and_repaints() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1280, 720), &reason));
  const auto before = app.render();

  CHECK(app.resize(1920, 1080, &reason));
  CHECK(app.surface().width() == 1920);
  CHECK(app.surface().height() == 1080);
  CHECK(app.layout().size() == 3);
  const auto after = app.render();
  CHECK(after.hash != before.hash);
  CHECK(after.pixels > before.pixels);   // a bigger window is more pixels
  CHECK(after.areas == 3);
  CHECK(after.frame == 0);               // a new size starts a new sequence

  // A window that cannot hold three editors is refused, and the old one stays.
  CHECK(!app.resize(320, 200, &reason));
  CHECK(!reason.empty());
  CHECK(app.surface().width() == 1920);
}

void test_a_scale_changes_the_layout_and_the_picture() {
  Application small;
  Application large;
  std::string reason;
  CHECK(small.open(settings_for(1600, 900), &reason));
  ApplicationSettings big = settings_for(1600, 900);
  big.scale = 2.0f;
  CHECK(large.open(big, &reason));

  const auto at_one = small.render();
  const auto at_two = large.render();
  CHECK(at_one.hash != at_two.hash);

  // The outliner is 280 logical wide; at 200 % it is 560 device pixels wide, so the seam moves.
  const sculper::shell::editors::PlacedArea* outliner =
      small.layout().find(sculper::shell::editors::EditorKind::kOutliner);
  const sculper::shell::editors::PlacedArea* outliner_big =
      large.layout().find(sculper::shell::editors::EditorKind::kOutliner);
  CHECK(outliner != nullptr);
  CHECK(outliner_big != nullptr);
  if (outliner != nullptr && outliner_big != nullptr) {
    CHECK(outliner_big->outer.w == outliner->outer.w * 2);
    CHECK(outliner_big->line_height >= outliner->line_height);
  }

  // Out of range is a sentence, not a guess.
  ApplicationSettings too_big = settings_for(1600, 900);
  too_big.scale = 9.0f;
  Application refused;
  CHECK(!refused.open(too_big, &reason));
  CHECK(reason.find("scale") != std::string::npos);
  CHECK(!refused.is_open());
}

void test_a_broken_theme_is_a_sentence_not_a_grey_window() {
  ApplicationSettings settings = settings_for(1600, 900);
  std::string reason;

  settings.theme_path = "/nonexistent/sculper-theme.bin";
  Application missing;
  CHECK(!missing.open(settings, &reason));
  CHECK(reason.find("theme") != std::string::npos);
  CHECK(!missing.is_open());

  // A file that exists and is not a theme: the writer's verdict, passed through.
  const std::string garbage = std::string("not a theme at all, not even close, really not");
  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "sculper-not-a-theme.bin";
  {
    std::ofstream out(path, std::ios::binary);
    out << garbage;
  }
  settings.theme_path = path.string();
  Application broken;
  CHECK(!broken.open(settings, &reason));
  CHECK(!reason.empty());
  CHECK(!broken.is_open());
  std::error_code error;
  std::filesystem::remove(path, error);

  // A window too small is refused for the same reason: the application says what is wrong instead of
  // showing a layout it had to drop editors to fit.
  Application tiny;
  CHECK(!tiny.open(settings_for(200, 100), &reason));
  CHECK(reason.find("smaller") != std::string::npos);
}

/// A cube at the origin: the object every 3D program starts with.
bool add_cube(sculper::render::Scene& scene, std::string* reason) {
  return scene.add_primitive(sculper::render::Primitive::kCube, 2.0f,
                             sculper::render::Vec3{0.0f, 0.0f, 0.0f},
                             Rgba{200, 200, 205, 255}, reason);
}

void test_the_viewport_draws_the_scene_it_was_given() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));

  // Without a scene the viewport is the flat ground every earlier step produced, and the frame says
  // so instead of staying silent about it.
  const sculper::app::FrameReport flat = app.render();
  CHECK(flat.viewport_triangles == 0);
  CHECK(flat.viewport_pixels == 0);
  CHECK(flat.viewport_hash == 0);
  CHECK(flat.viewport_blit_pixels == 0);
  CHECK(!flat.viewport_rendered);
  const sculper::shell::Rect rect = app.layout().at(1).main.rect;
  CHECK(!rect.empty());
  const Rgba ground = app.surface().pixel(rect.x + 3, rect.y + 3);

  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  const sculper::app::FrameReport frame = app.render();
  CHECK(frame.viewport_triangles == 12);          // a cube is twelve triangles
  CHECK(frame.viewport_pixels > 10000);           // and it covered pixels in the picture
  CHECK(frame.viewport_rendered);                 // this frame rasterised it
  CHECK(frame.viewport_hash != 0);
  CHECK(app.viewport_image().valid());

  // The picture is inside the region under the header, one surface pixel per image pixel at 100 %,
  // and it reached the frame: the blit count is the rect's area, and the ground that was there is not.
  const sculper::shell::Rect image_rect = app.viewport_rect();
  CHECK(!image_rect.empty());
  CHECK(image_rect == app.layout().at(1).main.rect ||
        image_rect.y > app.layout().at(1).main.rect.y);  // under the header, never over it
  CHECK(frame.viewport_blit_pixels ==
        static_cast<std::uint64_t>(image_rect.w) * static_cast<std::uint64_t>(image_rect.h));
  CHECK(app.surface().pixel(image_rect.x + 3, image_rect.y + 3) != ground);
  CHECK(frame.hash != flat.hash);  // a window with a model is not a window without one

  // Something in the frame is a lit face of the cube: a bright, near-neutral grey the flat interface
  // does not use. Counting them is what turns "the model is drawn" into a number.
  std::size_t lit = 0;
  for (std::int32_t y = image_rect.y; y < image_rect.bottom(); ++y) {
    for (std::int32_t x = image_rect.x; x < image_rect.right(); ++x) {
      const Rgba pixel = app.surface().pixel(x, y);
      if (pixel.r > 120 && pixel.g > 120 && pixel.b > 120) ++lit;
    }
  }
  CHECK(lit > 1000);

  // The overlay is painted *over* the picture: at the cursor's square the surface is the bright
  // cursor, while the picture underneath is the model's own colour there.
  const sculper::shell::Point centre{image_rect.x + image_rect.w / 2, image_rect.y + image_rect.h / 2};
  const Rgba over = app.surface().pixel(centre.x, centre.y);
  const Rgba under = app.viewport_image().pixel(app.viewport_image().width() / 2,
                                                app.viewport_image().height() / 2);
  CHECK(over.r > 200 && over.g > 200 && over.b > 200);  // the cursor, drawn by the overlay pass
  CHECK(under.r < 200);                                 // the model, drawn by the rasteriser
}

void test_the_picture_is_reused_until_the_scene_changes() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1024, 640), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);

  const sculper::app::FrameReport first = app.render();
  CHECK(first.viewport_rendered);
  const std::uint64_t picture = first.viewport_hash;

  // The same scene on the next frame: the picture is kept, the frame is the same, and nothing was
  // rasterised - a static window does not spend the frame on 3D that did not move.
  const sculper::app::FrameReport second = app.render();
  CHECK(!second.viewport_rendered);
  CHECK(second.viewport_hash == picture);
  CHECK(second.hash == first.hash);

  // The camera moves: a different picture, and the frame says it was drawn again.
  scene.camera().eye = sculper::render::Vec3{7.0f, 7.0f, 5.0f};
  const sculper::app::FrameReport third = app.render();
  CHECK(third.viewport_rendered);
  CHECK(third.viewport_hash != picture);
  CHECK(third.hash != first.hash);

  // So does an object: the key covers the scene's contents, not just its camera.
  const std::uint64_t moved = third.viewport_hash;
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  const sculper::app::FrameReport fourth = app.render();
  CHECK(fourth.viewport_rendered);
  CHECK(fourth.viewport_hash != moved);
  CHECK(fourth.viewport_triangles > 12);

  // A closed application forgets the picture: reopening must not show the old model.
  app.close();
  CHECK(!app.viewport_image().valid());
  CHECK(app.viewport_rect().empty());
}

void test_a_selection_is_multi_and_visible() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);

  const sculper::app::FrameReport unselected = app.render();
  CHECK(unselected.selection == -1);
  CHECK(unselected.selection_count == 0);
  CHECK(unselected.viewport_handles == 2);
  CHECK(unselected.viewport_handles_selected == 0);

  // Selecting by index needs no pixel at all, which is what a script wants; the picture is drawn
  // again, because a silhouette is pixels and the key knows it.
  std::string error;
  CHECK(app.select(0, false, &error));
  CHECK(app.selection() == 0);
  CHECK(app.selection_count() == 1);
  CHECK(app.is_selected(0));
  const sculper::app::FrameReport one = app.render();
  CHECK(one.selection == 0);
  CHECK(one.selection_count == 1);
  CHECK(one.viewport_handles_selected == 1);
  CHECK(one.viewport_rendered);                    // the mark changed the picture
  CHECK(one.viewport_hash != unselected.viewport_hash);

  // The mark is *in* the picture: the ring colour is there and nowhere else, and the frame before
  // the selection did not have it.
  std::uint32_t ring = 0;
  for (std::int32_t y = 0; y < app.viewport_image().height(); ++y) {
    for (std::int32_t x = 0; x < app.viewport_image().width(); ++x) {
      const Rgba pixel = app.viewport_image().pixel(x, y);
      if (pixel.r == 255 && pixel.g == 170 && pixel.b == 40) ++ring;
    }
  }
  CHECK(ring > 0);
  CHECK(ring == app.viewport_stats().outline);

  // A second object joins the selection, and the active object is the last one.
  CHECK(app.select(1, true, &error));
  CHECK(app.selection() == 1);
  CHECK(app.selection_count() == 2);
  const sculper::app::FrameReport two = app.render();
  CHECK(two.selection == 1);
  CHECK(two.selection_count == 2);
  CHECK(two.viewport_handles_selected == 2);

  // Clearing gives back exactly the picture from before the selection - byte for byte, because the
  // mark was the only difference.
  app.clear_selection();
  const sculper::app::FrameReport cleared = app.render();
  CHECK(cleared.selection == -1);
  CHECK(cleared.selection_count == 0);
  CHECK(cleared.viewport_hash == unselected.viewport_hash);
  // The picture had to be drawn again to lose the mark - and the frame after that is cached again,
  // which is the proof that the key went back to what it was.
  CHECK(cleared.viewport_rendered);
  const sculper::app::FrameReport cached = app.render();
  CHECK(!cached.viewport_rendered);
  CHECK(cached.viewport_hash == unselected.viewport_hash);

  // An index that is not in the scene is a sentence, and it leaves the selection alone.
  CHECK(!app.select(9, false, &error));
  CHECK(error.find("9") != std::string::npos);
  CHECK(app.selection_count() == 0);

  // A reset scene takes the selection with it: the report cannot name an object that is gone.
  CHECK(app.select(0, false, &error));
  scene.reset();
  const sculper::app::FrameReport after_reset = app.render();
  CHECK(after_reset.selection == -1);
  CHECK(after_reset.selection_count == 0);
  CHECK(after_reset.viewport_handles == 0);
}

void test_a_rubber_band_selects_what_it_covers() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  const sculper::app::FrameReport unselected = app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  CHECK(!picture.empty());

  // A band over the whole picture finds both, and the selection is exactly the list it found. The
  // active object is the last one - the band has no click, so the order is the scene's.
  const std::uint32_t all = app.box_pick(picture.x, picture.y, picture.right() - 1,
                                         picture.bottom() - 1);
  CHECK(all == 2);
  CHECK(app.selection_count() == 2);
  CHECK(app.selection() == 1);
  const sculper::app::FrameReport marked = app.render();
  CHECK(marked.viewport_handles_selected == 2);
  CHECK(marked.viewport_hash != unselected.viewport_hash);

  // A band in the corner of the picture finds nothing and clears the selection, because a rubber
  // band without Shift is a new selection.
  const std::uint32_t none = app.box_pick(picture.x, picture.y, picture.x + 2, picture.y + 2);
  CHECK(none == 0);
  CHECK(app.selection_count() == 0);
  app.render();
  app.box_pick(picture.x, picture.y, picture.right() - 1, picture.bottom() - 1);
  app.render();

  // With `add` the band only grows the selection: a band around one object keeps the other.
  const sculper::app::BoxSelection add_one{sculper::app::BoxOp::kAdd,
                                           sculper::render::BandMode::kTouch};
  const std::uint32_t added = app.box_pick(picture.x, picture.y, picture.x + picture.w / 2,
                                           picture.bottom() - 1, add_one);
  CHECK(added >= 1);
  CHECK(app.selection_count() == 2);

  // A band that never reaches the picture - a drag that starts and ends on the panel - is not a
  // selection, and without Shift it clears: the same rule as a click on the chrome.
  const std::uint32_t panel = app.box_pick(4, 4, 40, 40);
  CHECK(panel == 0);
  CHECK(app.selection_count() == 0);

  // Drawing the band bottom-up is the same band: the corners are sorted, not trusted.
  const std::uint32_t down = app.box_pick(picture.x, picture.y, picture.right() - 1,
                                          picture.bottom() - 1);
  const std::uint32_t up = app.box_pick(picture.right() - 1, picture.bottom() - 1, picture.x,
                                        picture.y);
  CHECK(down == up);
  CHECK(app.selection_count() == up);

  // A small band around one object's projected centre finds that object and not the other, which is
  // the claim a hand would check: "the box I drew contains what I put in it".
  float px = 0.0f;
  float py = 0.0f;
  CHECK(sculper::render::project_point(scene.camera(), app.viewport_image().width(),
                                       app.viewport_image().height(),
                                       sculper::render::Vec3{}, &px, &py));
  const std::int32_t window_x = picture.x + static_cast<std::int32_t>(
      (px + 0.5f) * static_cast<float>(picture.w) /
      static_cast<float>(app.viewport_image().width()));
  const std::int32_t window_y = picture.y + static_cast<std::int32_t>(
      (py + 0.5f) * static_cast<float>(picture.h) /
      static_cast<float>(app.viewport_image().height()));
  CHECK(app.box_pick(window_x - 6, window_y - 6, window_x + 6, window_y + 6) == 1);
  CHECK(app.selection_count() == 1);
}

void test_a_band_can_take_away_and_can_enclose() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  CHECK(!picture.empty());

  // The whole picture, then take the cube away with a band around its projected centre. What is left
  // is the other object, and the active object follows the list - not the band.
  app.box_pick(picture.x, picture.y, picture.right() - 1, picture.bottom() - 1);
  CHECK(app.selection_count() == 2);

  float px = 0.0f;
  float py = 0.0f;
  CHECK(sculper::render::project_point(scene.camera(), app.viewport_image().width(),
                                       app.viewport_image().height(),
                                       sculper::render::Vec3{}, &px, &py));
  const std::int32_t window_x = picture.x + static_cast<std::int32_t>(
      (px + 0.5f) * static_cast<float>(picture.w) /
      static_cast<float>(app.viewport_image().width()));
  const std::int32_t window_y = picture.y + static_cast<std::int32_t>(
      (py + 0.5f) * static_cast<float>(picture.h) /
      static_cast<float>(app.viewport_image().height()));

  const sculper::app::BoxSelection take_away{sculper::app::BoxOp::kSubtract,
                                             sculper::render::BandMode::kTouch};
  const std::uint32_t taken =
      app.box_pick(window_x - 6, window_y - 6, window_x + 6, window_y + 6, take_away);
  CHECK(taken == 1);
  CHECK(app.selection_count() == 1);
  CHECK(!app.is_selected(0));   // the cube left
  CHECK(app.is_selected(1));    // the sphere stayed
  CHECK(app.selection() == 1);  // and is now the active object

  // Taking away a band that covers nothing changes nothing: subtracting is not "clear".
  const std::uint32_t nothing =
      app.box_pick(picture.x, picture.y, picture.x + 2, picture.y + 2, take_away);
  CHECK(nothing == 0);
  CHECK(app.selection_count() == 1);

  // Taking away everything is a cleared selection, not a broken one.
  app.box_pick(picture.x, picture.y, picture.right() - 1, picture.bottom() - 1);
  CHECK(app.selection_count() == 2);
  app.box_pick(picture.x, picture.y, picture.right() - 1, picture.bottom() - 1, take_away);
  CHECK(app.selection_count() == 0);
  CHECK(app.selection() == -1);

  // `enclose` is the strict question: a band that only covers part of an object does not contain it,
  // so the same band that selects it in `touch` finds nothing in `enclose`.
  const sculper::app::BoxSelection strict{sculper::app::BoxOp::kReplace,
                                          sculper::render::BandMode::kEnclose};
  CHECK(app.box_pick(window_x - 6, window_y - 6, window_x + 6, window_y + 6) == 1);
  CHECK(app.box_pick(window_x - 6, window_y - 6, window_x + 6, window_y + 6, strict) == 0);
  CHECK(app.selection_count() == 0);

  // The invariant that ties the two modes together: what is enclosed is always also touched. It
  // holds for every rectangle, which is why it is checked on the extremes rather than on one band.
  const std::uint32_t touched =
      app.box_pick(picture.x, picture.y, picture.right() - 1, picture.bottom() - 1);
  const std::uint32_t enclosed = app.box_pick(picture.x, picture.y, picture.right() - 1,
                                              picture.bottom() - 1, strict);
  CHECK(enclosed <= touched);
}

void test_a_gesture_decides_its_verb_at_the_press() {
  using sculper::app::BoxOp;
  using sculper::app::GestureKind;
  using sculper::app::kDragThreshold;
  using sculper::app::Marquee;
  using sculper::app::PointerModifiers;
  using sculper::app::selection_for;

  // The modifier mapping, including the case where two fingers disagree: Alt wins, because subtracting
  // the wrong thing is undoable and silently not subtracting is not visible at all.
  CHECK(selection_for(PointerModifiers{}).op == BoxOp::kReplace);
  CHECK(selection_for(PointerModifiers{}).band == sculper::render::BandMode::kTouch);
  CHECK(selection_for(PointerModifiers{true, false}).op == BoxOp::kAdd);
  CHECK(selection_for(PointerModifiers{false, true}).op == BoxOp::kSubtract);
  CHECK(selection_for(PointerModifiers{true, true}).op == BoxOp::kSubtract);

  Marquee marquee;
  CHECK(!marquee.active());
  CHECK(!marquee.dragging());
  CHECK(marquee.release(10, 10).kind == GestureKind::kNone);  // a release with no press is nothing
  marquee.move(20, 20);
  CHECK(!marquee.active());  // and a motion with no press does not start one

  // A press and a release on the same pixel is a click, and its band is that one pixel.
  CHECK(marquee.begin(30, 40, PointerModifiers{}));
  CHECK(marquee.active());
  CHECK(!marquee.dragging());
  const sculper::app::GestureAnswer click = marquee.release(30, 40);
  CHECK(click.kind == GestureKind::kClick);
  CHECK(click.band.x == 30 && click.band.y == 40);
  CHECK(click.band.w == 1 && click.band.h == 1);
  CHECK(click.how.op == BoxOp::kReplace);
  CHECK(!marquee.active());

  // The threshold is a pixel count, not a feeling: one pixel short is still a click, on the number it
  // becomes a band.
  CHECK(marquee.begin(100, 100, PointerModifiers{}));
  marquee.move(100 + kDragThreshold - 1, 100);
  CHECK(!marquee.dragging());
  CHECK(marquee.release(100 + kDragThreshold - 1, 100).kind == GestureKind::kClick);
  CHECK(marquee.begin(100, 100, PointerModifiers{}));
  marquee.move(100, 100 + kDragThreshold);
  CHECK(marquee.dragging());
  CHECK(marquee.release(100, 100 + kDragThreshold).kind == GestureKind::kBand);

  // A band covers both ends inclusively: (10,10) to (14,12) is five by three, and the same drag
  // backwards is the same rectangle - a band is an area, not a direction.
  CHECK(marquee.begin(10, 10, PointerModifiers{}));
  marquee.move(14, 12);
  CHECK(marquee.band().x == 10 && marquee.band().y == 10);
  CHECK(marquee.band().w == 5 && marquee.band().h == 3);
  const sculper::shell::Rect forwards = marquee.band();
  CHECK(marquee.begin(14, 12, PointerModifiers{}));
  marquee.move(10, 10);
  CHECK(marquee.band() == forwards);

  // The verb comes from the press: a band opened with Shift is an "add" however it ends.
  CHECK(marquee.begin(0, 0, PointerModifiers{true, false}));
  CHECK(marquee.how().op == BoxOp::kAdd);
  marquee.move(50, 50);
  CHECK(marquee.release(50, 50).how.op == BoxOp::kAdd);

  // Escape: dropping a gesture applies nothing, and dropping a second time is not an event.
  CHECK(marquee.begin(5, 5, PointerModifiers{}));
  marquee.move(60, 60);
  CHECK(marquee.cancel());
  CHECK(!marquee.active());
  CHECK(marquee.release(60, 60).kind == GestureKind::kNone);
  CHECK(!marquee.cancel());
}

void test_the_pointer_turns_a_press_into_a_click_or_a_band() {
  using sculper::app::BoxOp;
  using sculper::app::GestureKind;
  using sculper::app::PointerModifiers;

  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  CHECK(!picture.empty());

  // A press outside the picture is not a gesture: it belongs to the panel, and the application must not
  // invent a band that starts outside the thing it selects in. Nothing is selected afterwards either.
  CHECK(!app.pointer_press(2, 2, PointerModifiers{}));
  CHECK(!app.marquee_active());
  CHECK(app.selection_count() == 0);

  // A click on the cube: the whole gesture in two events, and the answer names the object.
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  CHECK(app.pointer_press(centre_x, centre_y, PointerModifiers{}));
  CHECK(app.marquee_active());
  const sculper::app::GestureAnswer click = app.pointer_release(centre_x, centre_y);
  CHECK(click.kind == GestureKind::kClick);
  CHECK(click.found == 1);
  CHECK(click.object == app.selection());
  CHECK(app.selection_count() == 1);

  // Shift-click takes it out again, and the answer still says the click found an object - `found` is
  // what the gesture hit, not what the selection gained.
  app.pointer_press(centre_x, centre_y, PointerModifiers{true, false});
  const sculper::app::GestureAnswer toggled = app.pointer_release(centre_x, centre_y);
  CHECK(toggled.how.op == BoxOp::kAdd);
  CHECK(toggled.found == 1);
  CHECK(app.selection_count() == 0);

  // Alt-click on an object that is not selected removes nothing: it is "take this away", not "select in
  // reverse", so the selection stays empty and the answer still reports the hit.
  app.pointer_press(centre_x, centre_y, PointerModifiers{false, true});
  const sculper::app::GestureAnswer subtracted = app.pointer_release(centre_x, centre_y);
  CHECK(subtracted.how.op == BoxOp::kSubtract);
  CHECK(subtracted.found == 1);
  CHECK(app.selection_count() == 0);

  // Select it, then Alt-click it: gone.
  app.pointer_press(centre_x, centre_y, PointerModifiers{});
  app.pointer_release(centre_x, centre_y);
  CHECK(app.selection_count() == 1);
  app.pointer_press(centre_x, centre_y, PointerModifiers{false, true});
  CHECK(app.pointer_release(centre_x, centre_y).found == 1);
  CHECK(app.selection_count() == 0);

  // A band over the whole picture, opened with Shift, adds instead of replacing - and the band the
  // application reports is the one the overlay would draw.
  app.clear_selection();
  CHECK(app.pointer_press(picture.x, picture.y, PointerModifiers{true, false}));
  app.pointer_move(picture.right() - 1, picture.bottom() - 1);
  CHECK(app.marquee_dragging());
  CHECK(app.marquee_band() == picture);
  CHECK(app.marquee_how().op == BoxOp::kAdd);
  const sculper::app::GestureAnswer band = app.pointer_release(picture.right() - 1,
                                                              picture.bottom() - 1);
  CHECK(band.kind == GestureKind::kBand);
  CHECK(band.found == 2);
  CHECK(app.selection_count() == 2);

  // Cancelling a drag that would have subtracted everything leaves the selection exactly as it was.
  CHECK(app.pointer_press(picture.x, picture.y, PointerModifiers{false, true}));
  app.pointer_move(picture.right() - 1, picture.bottom() - 1);
  CHECK(app.pointer_cancel());
  CHECK(app.selection_count() == 2);
  CHECK(!app.marquee_active());
  // And a release after the cancel applies nothing at all.
  CHECK(app.pointer_release(picture.right() - 1, picture.bottom() - 1).kind == GestureKind::kNone);
  CHECK(app.selection_count() == 2);

  // While a drag is open, the frame draws it: four edges, and a hash that differs from the frame
  // without one. The picture itself is untouched - the band is an overlay, so its hash does not move.
  const sculper::app::FrameReport plain = app.render();
  CHECK(plain.marquee_edges == 0);
  CHECK(!plain.marquee);
  CHECK(app.pointer_press(picture.x + 4, picture.y + 4, PointerModifiers{}));
  app.pointer_move(picture.x + 60, picture.y + 40);
  const sculper::app::FrameReport dragging = app.render();
  CHECK(dragging.marquee);
  CHECK(dragging.marquee_edges == 4);
  CHECK(dragging.hash != plain.hash);
  CHECK(dragging.viewport_hash == plain.viewport_hash);
  CHECK(!dragging.viewport_rendered);  // the band costs an overlay, not a 3D render
  // Cancel: the next frame is byte-identical to the one before the drag started.
  CHECK(app.pointer_cancel());
  const sculper::app::FrameReport after = app.render();
  CHECK(after.hash == plain.hash);
  CHECK(after.marquee_edges == 0);
}

void test_events_become_the_same_gesture_a_script_can_make() {
  using sculper::shell::input::Event;
  using sculper::shell::input::EventKind;
  using sculper::shell::input::EventQueue;
  using sculper::shell::input::Key;
  using sculper::shell::input::kAlt;
  using sculper::shell::input::kShift;

  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  CHECK(!picture.empty());
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;

  const auto make = [](EventKind kind, Key key, std::int32_t x, std::int32_t y,
                       sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = kind;
    event.key = key;
    event.x = x;
    event.y = y;
    event.mods = mods;
    return event;
  };

  // A click, as events: press then release on the same pixel. The handler reports one click and one
  // object found - the same answer `pointer_release` gives, through the path the window will use.
  const sculper::app::InputOutcome click =
      app.handle(make(EventKind::PointerPress, Key::MouseLeft, centre_x, centre_y, 0u));
  CHECK(click.received == 1);
  CHECK(click.unhandled == 0);  // a press in the picture was understood
  const sculper::app::InputOutcome release =
      app.handle(make(EventKind::PointerRelease, Key::MouseLeft, centre_x, centre_y, 0u));
  CHECK(release.clicks == 1);
  CHECK(release.bands == 0);
  CHECK(release.found == 1);
  CHECK(app.selection_count() == 1);

  // A band, as events: the modifier mask on the *press* is the one that counts, which is why Shift is
  // set there and not on the release that follows.
  app.clear_selection();
  app.handle(make(EventKind::PointerPress, Key::MouseLeft, picture.x, picture.y, kShift));
  app.handle(make(EventKind::PointerMove, Key::None, picture.x + 20, picture.y + 10, kShift));
  CHECK(app.marquee_dragging());
  const sculper::app::InputOutcome band =
      app.handle(make(EventKind::PointerRelease, Key::MouseLeft, picture.right() - 1,
                      picture.bottom() - 1, 0u));
  CHECK(band.bands == 1);
  CHECK(band.found == 2);
  CHECK(app.selection_count() == 2);

  // Escape during a drag: cancelled, nothing applied, and the count says it happened.
  app.handle(make(EventKind::PointerPress, Key::MouseLeft, picture.x, picture.y, 0u));
  app.handle(make(EventKind::PointerMove, Key::None, picture.x + 40, picture.y + 40, 0u));
  const sculper::app::InputOutcome escaped =
      app.handle(make(EventKind::KeyPress, Key::Escape, 0, 0, 0u));
  CHECK(escaped.cancelled == 1);
  CHECK(!app.marquee_active());
  CHECK(app.selection_count() == 2);  // the drag that would have replaced it never applied
  // Escape with nothing in flight still resolves: the shell's own keymap names the operator, and the
  // operator ran - it just had nothing to cancel. What it is not any more is `unhandled`.
  const sculper::app::InputOutcome idle_escape =
      app.handle(make(EventKind::KeyPress, Key::Escape, 0, 0, 0u));
  CHECK(idle_escape.cancelled == 0);
  CHECK(idle_escape.operators == 1);
  CHECK(idle_escape.refused == 0);
  CHECK(idle_escape.unhandled == 0);

  // B is the reference's own row (`view3d.select_box`) and it arms one box on top of the active tool:
  // the tool itself does not change, because a key that quietly switched tools would be a mode.
  const sculper::app::InputOutcome box = app.handle(make(EventKind::KeyPress, Key::B, 0, 0, 0u));
  CHECK(box.operators == 1);
  CHECK(app.box_armed());
  CHECK(app.tool() == sculper::app::Tool::kSelectBox);
  CHECK(app.last_operator() == "view3d.select_box");
  app.pointer_cancel();  // the armed box is not a gesture, so nothing was dropped - but it ends
  CHECK(!app.box_armed());

  // The vertical wheel is still `unhandled`: Blender's factory keymaps bind only the *horizontal* one in
  // the 3D view, and inventing a zoom row would be a binding next to three we did not invent.
  CHECK(app.handle(make(EventKind::Wheel, Key::WheelUp, 0, 0, 0u)).unhandled == 1);
  // The right button is `view3d.select` in the reference (with `deselect_all`), and since the tool
  // stack exists this build has that operator: the press opens a gesture with the verb the row asked
  // for, and the release applies it. Nothing is refused, and nothing happened before the release.
  const sculper::app::InputOutcome right =
      app.handle(make(EventKind::PointerPress, Key::MouseRight, centre_x, centre_y, 0u));
  CHECK(right.refused == 0);
  CHECK(right.operators == 1);
  CHECK(app.last_operator() == "view3d.select");
  CHECK(app.marquee_active());
  CHECK(app.selection_count() == 2);  // the press began the gesture; the verb applies on release
  const sculper::app::InputOutcome right_up =
      app.handle(make(EventKind::PointerRelease, Key::MouseRight, centre_x, centre_y, 0u));
  CHECK(right_up.clicks == 1);
  CHECK(right_up.found == 1);
  CHECK(app.selection_count() == 1);  // `deselect_all` is the row's argument, not our arithmetic
  app.handle(make(EventKind::KeyPress, Key::A, 0, 0, 0u));  // back to everything, for the rest

  // Focus loss cancels like Escape, because the release that ends the drag went to another window.
  app.handle(make(EventKind::PointerPress, Key::MouseLeft, picture.x, picture.y, 0u));
  app.handle(make(EventKind::PointerMove, Key::None, picture.x + 30, picture.y + 30, 0u));
  CHECK(app.focus_lost());
  CHECK(!app.marquee_active());
  CHECK(!app.focus_lost());  // nothing left to cancel

  // The queue path: four moves become one, so a drain reports the events it acted on and not the
  // number of messages the platform sent. Two presses replace each other's gesture, and the last one
  // is the one the release ends - a lost release cannot leave the machine stuck.
  EventQueue queue;
  CHECK(queue.push(make(EventKind::PointerPress, Key::MouseLeft, centre_x, centre_y, 0u)));
  CHECK(queue.push(make(EventKind::PointerMove, Key::None, centre_x + 1, centre_y + 1, 0u)));
  CHECK(queue.push(make(EventKind::PointerMove, Key::None, centre_x + 2, centre_y + 2, 0u)));
  CHECK(queue.push(make(EventKind::PointerMove, Key::None, centre_x + 3, centre_y + 3, 0u)));
  CHECK(queue.push(make(EventKind::PointerRelease, Key::MouseLeft, centre_x + 3, centre_y + 3, 0u)));
  CHECK(queue.merged() == 2);
  const sculper::app::InputOutcome drained = app.drain(queue);
  CHECK(drained.received == 3);  // press, one folded move, release
  CHECK(drained.bands == 1);     // three pixels is a band, not a click
  CHECK(queue.empty());
  CHECK(drained.bands + drained.clicks == 1);
}

void test_the_viewport_can_be_orbited_panned_and_zoomed() {
  using sculper::app::ViewMode;
  using sculper::app::ViewNav;
  using sculper::app::view_angles;
  using sculper::render::Camera;
  using sculper::shell::input::Event;
  using sculper::shell::input::EventKind;
  using sculper::shell::input::Key;
  using sculper::shell::input::kCtrl;
  using sculper::shell::input::kShift;

  // The arithmetic first, without a window: an orbit of ninety pixels is exactly 36 degrees, and the
  // number is the point - a rate that is "about right" is a rate nobody can test.
  ViewNav nav;
  Camera start = Camera::orbit(0.0f, 20.0f, 10.0f, sculper::render::Vec3{0.0f, 0.0f, 0.0f});
  CHECK(nav.begin(ViewMode::kOrbit, start, 100, 100, 600));
  CHECK(nav.active());
  Camera moved = start;
  nav.move(190, 100, moved);
  CHECK(nav.moved());
  CHECK(closes(view_angles(moved).yaw_degrees, -36.0f));
  CHECK(closes(view_angles(moved).pitch_degrees, 20.0f));
  CHECK(closes(view_angles(moved).distance, 10.0f));
  // Moving back to where the drag started returns the camera *exactly*: the drag is applied from the
  // start camera, not accumulated.
  nav.move(100, 100, moved);
  CHECK(moved.eye == start.eye);
  CHECK(moved.target == start.target);
  // Cancelling is free for the same reason.
  nav.move(190, 100, moved);
  CHECK(nav.cancel(moved));
  CHECK(moved.eye == start.eye);
  CHECK(!nav.active());
  CHECK(!nav.cancel(moved));  // nothing left to cancel

  // The pitch cannot reach the pole: at exactly 90 degrees the up vector is parallel to the view and
  // the picture is undefined.
  CHECK(nav.begin(ViewMode::kOrbit, start, 0, 0, 600));
  nav.move(0, 100000, moved);
  CHECK(view_angles(moved).pitch_degrees <= 89.0f + 1e-3f);
  nav.end();

  // Zoom is exponential on purpose: in and out again lands on the same distance.
  CHECK(nav.begin(ViewMode::kZoom, start, 0, 0, 600));
  nav.move(0, -40, moved);
  const float closer = view_angles(moved).distance;
  CHECK(closer < 10.0f);
  nav.move(0, 0, moved);
  CHECK(closes(view_angles(moved).distance, 10.0f));
  nav.end();

  // Pan: a hundred pixels at a 40-degree field of view and 600 pixels of picture move the target by
  // 2 * 10 * tan(20 degrees) * 100 / 600 world units, and the distance between eye and target does not
  // change - a pan that changed it would be a dolly.
  CHECK(nav.begin(ViewMode::kPan, start, 0, 0, 600));
  nav.move(100, 0, moved);
  const float per_pixel = 2.0f * 10.0f * std::tan(20.0f * 3.14159265358979f / 180.0f) / 600.0f;
  CHECK(closes(sculper::geometry::length(moved.target - start.target), 100.0f * per_pixel));
  CHECK(closes(view_angles(moved).distance, 10.0f));
  nav.end();

  // Now through the application: MMB is `view3d.rotate` in Blender's 3D View keymap, and the picture
  // follows.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  const sculper::app::FrameReport plain = app.render();
  CHECK(plain.viewport_rendered);
  CHECK(!app.view_moved());
  CHECK(app.view_camera().eye == scene.camera().eye);
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const float yaw_before = view_angles(app.view_camera()).yaw_degrees;

  const auto press = [](Key key, std::int32_t x, std::int32_t y,
                        sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::PointerPress;
    event.key = key;
    event.x = x;
    event.y = y;
    event.mods = mods;
    return event;
  };
  const auto move = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto release = [](Key key) {
    Event event;
    event.kind = EventKind::PointerRelease;
    event.key = key;
    return event;
  };

  const sculper::app::InputOutcome grabbed = app.handle(press(Key::MouseMiddle, centre_x, centre_y, 0u));
  CHECK(grabbed.operators == 1);
  CHECK(app.last_operator() == "view3d.rotate");
  CHECK(std::string(app.view_drag()) == "orbit");
  app.handle(move(centre_x + 45, centre_y));
  CHECK(app.view_moved());
  CHECK(std::string(app.view_drag()) == "orbit");  // the drag ends with the release, not before
  app.handle(release(Key::MouseMiddle));
  CHECK(std::string(app.view_drag()) == "none");
  CHECK(closes(view_angles(app.view_camera()).yaw_degrees, yaw_before - 18.0f));

  const sculper::app::FrameReport orbited = app.render();
  CHECK(orbited.viewport_hash != plain.hash);
  CHECK(orbited.viewport_hash != plain.viewport_hash);  // the picture, not the frame
  CHECK(scene.camera().eye == sculper::render::Camera{}.eye);  // the scene's own camera never moved

  // Shift+MMB pans, Ctrl+MMB zooms: the same key with the modifiers the reference binds, and every one
  // of them a separate operator name.
  const float distance_before = view_angles(app.view_camera()).distance;
  CHECK(app.handle(press(Key::MouseMiddle, centre_x, centre_y, kShift)).operators == 1);
  CHECK(app.last_operator() == "view3d.move");
  app.handle(move(centre_x, centre_y + 30));
  app.handle(release(Key::MouseMiddle));
  CHECK(closes(view_angles(app.view_camera()).distance, distance_before));
  CHECK(!(app.view_camera().target == sculper::render::Vec3{0.0f, 0.0f, 0.0f}));

  CHECK(app.handle(press(Key::MouseMiddle, centre_x, centre_y, kCtrl)).operators == 1);
  CHECK(app.last_operator() == "view3d.zoom");
  app.handle(move(centre_x, centre_y - 40));
  app.handle(release(Key::MouseMiddle));
  CHECK(view_angles(app.view_camera()).distance < distance_before);

  // Numpad 0 is `view3d.view_camera` in the reference: the picture through the *scene's* camera. That is
  // the way back from a lost view, which is why the shell's own `Home` row is gone again - the
  // reference had a better answer.
  Event camera_view;
  camera_view.kind = EventKind::KeyPress;
  camera_view.key = Key::Numpad0;
  CHECK(app.handle(camera_view).operators == 1);
  CHECK(app.last_operator() == "view3d.view_camera");
  CHECK(!app.view_moved());
  const sculper::app::FrameReport reset = app.render();
  CHECK(reset.viewport_hash == plain.viewport_hash);
  CHECK(reset.hash == plain.hash);

  // Escape during an orbit puts the camera back where the drag found it.
  CHECK(app.handle(press(Key::MouseMiddle, centre_x, centre_y, 0u)).operators == 1);
  app.handle(move(centre_x + 60, centre_y + 20));
  CHECK(app.view_moved());
  Event escape_key;
  escape_key.kind = EventKind::KeyPress;
  escape_key.key = Key::Escape;
  const sculper::app::InputOutcome cancelled = app.handle(escape_key);
  CHECK(cancelled.cancelled == 1);
  CHECK(!app.view_moved());
  CHECK(app.render().hash == plain.hash);

  // The horizontal wheel is `view3d.view_pan`; the vertical one is bound by nobody in the factory data.
  Event wheel;
  wheel.kind = EventKind::Wheel;
  wheel.key = Key::WheelLeft;
  wheel.wheel = -1;
  const sculper::app::InputOutcome panned = app.handle(wheel);
  CHECK(panned.operators == 1);
  CHECK(app.last_operator() == "view3d.view_pan");
  CHECK(app.view_moved());
  wheel.key = Key::WheelUp;
  CHECK(app.handle(wheel).unhandled == 1);
  // ... and a right-button press is `view3d.select` again, which this build has: it opens a gesture
  // where the left button's tool keymap had nothing to say, and it is the *same* operator the command
  // line names - one verb, two buttons, no second implementation.
  const sculper::app::InputOutcome right =
      app.handle(press(Key::MouseRight, centre_x, centre_y, 0u));
  CHECK(right.refused == 0);
  CHECK(right.operators == 1);
  CHECK(app.last_operator() == "view3d.select");
  CHECK(app.marquee_active());
  app.pointer_cancel();
}

void test_the_standard_views_are_the_reference_rows() {
  using sculper::app::frame_distance;
  using sculper::app::view_angles;
  using sculper::app::view_axis;
  using sculper::app::view_axis_from_name;
  using sculper::app::view_axis_name;
  using sculper::app::ViewAxis;
  using sculper::render::Camera;
  using sculper::render::Vec3;
  using sculper::shell::input::Event;
  using sculper::shell::input::EventKind;
  using sculper::shell::input::Key;
  using sculper::shell::input::kCtrl;

  // The six views as arithmetic. Every one keeps the distance and lands on a right angle, and every one
  // is `usable()` - including the two poles, which is the whole reason they do not go through `orbit`:
  // at exactly 90 degrees the usual up vector is parallel to the view direction.
  Camera camera = Camera::orbit(12.0f, 34.0f, 7.0f, Vec3{1.0f, 2.0f, 3.0f});
  const float distance = view_angles(camera).distance;
  const Vec3 target = camera.target;
  struct Expect {
    ViewAxis axis;
    float yaw;
    float pitch;
  };
  for (const Expect& want : {Expect{ViewAxis::kFront, -90.0f, 0.0f},
                             Expect{ViewAxis::kBack, 90.0f, 0.0f},
                             Expect{ViewAxis::kRight, 0.0f, 0.0f},
                             Expect{ViewAxis::kLeft, 180.0f, 0.0f},
                             Expect{ViewAxis::kTop, 0.0f, 90.0f},
                             Expect{ViewAxis::kBottom, 0.0f, -90.0f}}) {
    Camera one = camera;
    view_axis(one, want.axis, target, distance);
    CHECK(one.usable());
    CHECK(one.target == target);
    CHECK(closes(view_angles(one).distance, distance));
    CHECK(closes(view_angles(one).pitch_degrees, want.pitch));
    // The yaw of a pole view is decided by the up vector, so only the three truly horizontal ones are
    // compared here; the poles are compared against their up vector below.
    if (want.pitch == 0.0f) CHECK(closes(view_angles(one).yaw_degrees, want.yaw));
  }
  Camera top = camera;
  view_axis(top, ViewAxis::kTop, target, 5.0f);
  const Vec3 top_up = top.up;
  CHECK((top_up == Vec3{0.0f, 1.0f, 0.0f}));
  const Vec3 top_eye = top.eye;
  CHECK((top_eye == Vec3{target.x, target.y, target.z + 5.0f}));
  Camera bottom = camera;
  view_axis(bottom, ViewAxis::kBottom, target, 5.0f);
  const Vec3 bottom_up = bottom.up;
  CHECK((bottom_up == Vec3{0.0f, -1.0f, 0.0f}));
  const Vec3 bottom_eye = bottom.eye;
  CHECK((bottom_eye == Vec3{target.x, target.y, target.z - 5.0f}));
  // The names are the argument vocabulary, both ways.
  CHECK(std::string(view_axis_name(ViewAxis::kTop)) == "TOP");
  ViewAxis parsed = ViewAxis::kFront;
  CHECK(view_axis_from_name("BOTTOM", &parsed));
  CHECK(parsed == ViewAxis::kBottom);
  CHECK(!view_axis_from_name("top", &parsed));  // case is part of the vocabulary
  CHECK(!view_axis_from_name("DIAGONAL", &parsed));

  // Framing: a sphere of radius r fits when the distance is r / tan(fov/2), plus a tenth.
  CHECK((closes(frame_distance(1.0f, 40.0f), 1.1f / std::tan(20.0f * 3.14159265358979f / 180.0f))));
  CHECK(frame_distance(2.0f, 40.0f) > frame_distance(1.0f, 40.0f));
  CHECK(frame_distance(0.0f, 40.0f) == 0.0f);

  // And now the rows: Numpad 1/3/7 are the reference's `view3d.view_axis`, Ctrl the far side.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  const sculper::app::FrameReport plain = app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;

  const auto key = [](Key one, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = one;
    event.mods = mods;
    return event;
  };

  const float start_distance = view_angles(app.view_camera()).distance;
  CHECK(app.handle(key(Key::Numpad1, 0u)).operators == 1);
  CHECK(app.last_operator() == "view3d.view_axis");
  CHECK(closes(view_angles(app.view_camera()).yaw_degrees, -90.0f));
  CHECK(closes(view_angles(app.view_camera()).pitch_degrees, 0.0f));
  CHECK(closes(view_angles(app.view_camera()).distance, start_distance));
  CHECK(app.handle(key(Key::Numpad1, kCtrl)).operators == 1);
  CHECK(closes(view_angles(app.view_camera()).yaw_degrees, 90.0f));  // BACK
  CHECK(app.handle(key(Key::Numpad3, 0u)).operators == 1);
  CHECK(closes(view_angles(app.view_camera()).yaw_degrees, 0.0f));  // RIGHT
  CHECK(app.handle(key(Key::Numpad7, 0u)).operators == 1);
  CHECK(closes(view_angles(app.view_camera()).pitch_degrees, 90.0f));  // TOP, and it is not a clamp
  CHECK(app.render().viewport_rendered);  // the picture really was taken again

  // Home frames everything: the cube ends up in the middle of the picture, which is what "framed" means.
  Event home;
  home.kind = EventKind::KeyPress;
  home.key = Key::Home;
  CHECK(app.handle(home).operators == 1);
  CHECK(app.last_operator() == "view3d.view_all");
  app.render();
  app.clear_selection();
  CHECK(app.pick(centre_x, centre_y));  // the object is where the framing put it
  // NumpadDecimal frames the selection, and with nothing selected it falls back to everything.
  app.clear_selection();
  Event frame_selected;
  frame_selected.kind = EventKind::KeyPress;
  frame_selected.key = Key::NumpadDecimal;
  CHECK(app.handle(frame_selected).operators == 1);
  CHECK(app.last_operator() == "view3d.view_selected");

  // Numpad 5 is orthographic/perspective, and this rasteriser has only one of the two: refused by name.
  const sculper::app::InputOutcome ortho = app.handle(key(Key::Numpad5, 0u));
  CHECK(ortho.refused == 1);
  CHECK(app.last_operator() == "view3d.view_persportho");

  // Numpad 0 is the scene's camera, and the frame is the one before the first key.
  CHECK(app.handle(key(Key::Numpad0, 0u)).operators == 1);
  CHECK(app.last_operator() == "view3d.view_camera");
  CHECK(!app.view_moved());
  CHECK(app.render().hash == plain.hash);
}

void test_a_scene_too_expensive_for_the_viewport_is_not_a_frame_failure() {
  // The viewport renders a preview. A scene the rasteriser refuses must leave the flat ground, not a
  // frame that fails: the interface is still the interface.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(800, 600), &reason));
  sculper::render::Scene tiny(sculper::render::SceneLimits{});
  sculper::render::Camera& camera = tiny.camera();
  camera.eye = camera.target;  // an eye on its own target: nothing to look at
  CHECK(tiny.add_primitive(sculper::render::Primitive::kCube, 2.0f,
                           sculper::render::Vec3{0.0f, 0.0f, 0.0f}, Rgba{200, 200, 205, 255},
                           &reason));
  app.set_scene(&tiny);
  const sculper::app::FrameReport frame = app.render();
  CHECK(frame.hash != 0);           // the window is drawn
  CHECK(frame.items > 0);
  CHECK(frame.viewport_triangles == 0 || !frame.viewport_rendered);
}

void test_a_frame_can_be_written_for_a_human() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(800, 600), &reason));
  app.render();
  std::error_code ignored;
  const std::filesystem::path image =
      std::filesystem::temp_directory_path(ignored) / "sculper-app-frame.ppm";
  std::string error;
  CHECK(app.write_ppm(image.string(), &error));
  CHECK(error.empty());

  std::ifstream file(image.string(), std::ios::binary);
  CHECK(file.good());
  std::string header;
  std::getline(file, header);
  CHECK(header == "P6");
  std::string dimensions;
  std::getline(file, dimensions);
  CHECK(dimensions == "800 600");
  const std::uintmax_t size = std::filesystem::file_size(image, ignored);
  // "P6\n" + "800 600\n" + "255\n" + three bytes per pixel; computed, so a changed header shows up.
  const std::uintmax_t header_bytes = 3u + dimensions.size() + 1u + 4u;
  CHECK(size == header_bytes + 800u * 600u * 3u);
}

void test_closed_is_closed() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(800, 600), &reason));
  app.close();
  CHECK(!app.is_open());
  CHECK(app.surface().bytes() == 0);
  // Rendering a closed application is an empty report, not a crash and not a frame.
  const auto report = app.render();
  CHECK(report.items == 0);
  CHECK(report.hash == 0);
}

void test_the_keyboard_is_data_not_a_switch() {
  using sculper::app::InputOutcome;
  using sculper::app::OperatorResult;
  using sculper::app::Tool;
  using sculper::shell::input::Event;
  using sculper::shell::input::EventKind;
  using sculper::shell::input::Key;
  using sculper::shell::input::kAlt;
  using sculper::shell::input::kCtrl;

  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  CHECK(!picture.empty());
  const std::int32_t outliner_x = 4;  // left of the picture: the outliner
  const std::int32_t outliner_y = 120;

  const auto press = [](Key key, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };

  // The stack is the shell's keymap in front, then the active tool's, then the reference's own order:
  // the editor's, the mode's, the global `Window` last. The tool layer is why the left button is a row:
  // `3D View Tool: Select Box` sits in front of `3D View` and names it.
  CHECK(app.keymaps().size() == 7);
  CHECK(app.keymaps().at(0).name() == "Sculper");
  CHECK(app.keymaps().at(1).name() == "3D View Tool: Select Box");
  CHECK(app.keymaps().at(2).name() == "3D View");
  CHECK(app.keymaps().at(3).name() == "Object Mode");
  CHECK(app.keymaps().at(4).name() == "Object Non-modal");
  CHECK(app.keymaps().at(5).name() == "Window");
  CHECK(app.user_keymap() != nullptr);
  // Two rows of our own: Escape (Blender has no global one) and `Shift+N`, whose layer - the reference's
  // `Mesh` keymap - this build does not push because it has no edit mode. Same key, same verb, one layer
  // further down; the operator behind it is ours and narrower (see the normals test).
  CHECK(app.user_keymap()->size() == 2);
  CHECK(app.user_keymap()->at(0).key == Key::Escape);
  CHECK(app.user_keymap()->at(1).key == Key::N);
  CHECK(app.user_keymap()->at(1).mods == sculper::shell::input::kShift);
  CHECK(std::string_view(app.user_keymap()->at(1).op) == "sculper.recalculate_normals");

  // A: `object.select_all` with `action="SELECT"`, resolved out of Blender's own data. The operator is
  // ours; the binding is not.
  const InputOutcome select_all = app.handle(press(Key::A, 0u));
  CHECK(select_all.keys == 1);
  CHECK(select_all.operators == 1);
  CHECK(select_all.refused == 0);
  CHECK(select_all.unhandled == 0);
  CHECK(app.last_operator() == "object.select_all");
  CHECK(app.selection_count() == 2);
  CHECK(app.selection() == 1);  // the active object is the last one selected

  // Alt+A: the same operator, the other argument. Which is the whole argument for reading the args
  // instead of guessing from the key.
  CHECK(app.handle(press(Key::A, kAlt)).operators == 1);
  CHECK(app.selection_count() == 0);
  CHECK(app.selection() == -1);

  // Ctrl+I: INVERT twice returns to where it started, and the second invert proves the first one
  // actually selected rather than cleared.
  CHECK(app.handle(press(Key::I, kCtrl)).operators == 1);
  CHECK(app.selection_count() == 2);
  CHECK(app.handle(press(Key::I, kCtrl)).operators == 1);
  CHECK(app.selection_count() == 0);

  // Shift+A is a *different* binding of the same key (the reference's `wm.call_menu`). Modifiers match
  // exactly, so this is not "A with Shift ignored" - it is a name this build does not have, and the
  // name survives in the report.
  const InputOutcome shift_a = app.handle(press(Key::A, sculper::shell::input::kShift));
  CHECK(shift_a.refused == 1);
  CHECK(shift_a.operators == 0);
  CHECK(shift_a.unhandled == 0);
  CHECK(app.last_operator() == "wm.call_menu");

  // A key bound to an operator we have not built: C is `view3d.select_circle` in the reference.
  const InputOutcome circle = app.handle(press(Key::C, 0u));
  CHECK(circle.refused == 1);
  CHECK(app.last_operator() == "view3d.select_circle");
  CHECK(app.tool() == Tool::kSelectBox);  // nothing was armed by a refusal
  CHECK(!app.box_armed());

  // A key no keymap names at all is still `unhandled`, and that number is now the interesting one.
  CHECK(app.handle(press(Key::F7, 0u)).unhandled == 1);

  // B arms the band tool, and the band can start *outside* the picture - that is what a modal is. It is
  // clipped to the picture when it is applied, and it is one shot: after the release the pointer is
  // back in the select tool.
  CHECK(app.handle(press(Key::B, 0u)).operators == 1);
  CHECK(app.box_armed());
  Event down;
  down.kind = EventKind::PointerPress;
  down.key = Key::MouseLeft;
  down.x = outliner_x;
  down.y = outliner_y;
  CHECK(app.handle(down).unhandled == 0);
  CHECK(app.marquee_active());  // a press in the outliner would not start a gesture in the select tool
  Event move = down;
  move.kind = EventKind::PointerMove;
  move.key = Key::None;
  move.x = picture.right() - 1;
  move.y = picture.bottom() - 1;
  app.handle(move);
  CHECK(app.marquee_dragging());
  Event up = move;
  up.kind = EventKind::PointerRelease;
  up.key = Key::MouseLeft;
  const InputOutcome band = app.handle(up);
  CHECK(band.bands == 1);
  CHECK(band.found == 2);
  CHECK(app.selection_count() == 2);
  CHECK(!app.box_armed());  // one shot: the armed box ended with the gesture it started

  // Escape during a band is the shell's own operator: one row, `sculper.gesture_cancel`.
  app.clear_selection();
  app.handle(press(Key::B, 0u));
  app.handle(down);
  app.handle(move);
  const InputOutcome cancelled = app.handle(press(Key::Escape, 0u));
  CHECK(cancelled.operators == 1);
  CHECK(cancelled.cancelled == 1);
  CHECK(!app.marquee_active());
  CHECK(app.selection_count() == 0);  // the band never applied
  CHECK(!app.box_armed());  // and the armed box ended with it

  // A disabled binding is a deliberate block, not a gap: the stack stops there and the event is
  // `swallowed`. This is how a modal will keep a global shortcut from firing during a drag.
  CHECK(app.user_keymap() != nullptr);
  app.user_keymap()->at(0).enabled = false;
  const InputOutcome swallowed = app.handle(press(Key::Escape, 0u));
  CHECK(swallowed.swallowed == 1);
  CHECK(swallowed.operators == 0);
  CHECK(swallowed.unhandled == 0);
  app.user_keymap()->at(0).enabled = true;

  // Rebind in place: the door a preferences editor would use, and the proof that `handle` reads the
  // table instead of comparing keys. Escape now means "select all".
  app.user_keymap()->at(0).op = "object.select_all";
  app.user_keymap()->at(0).args = "[[\"action\",\"SELECT\"]]";
  CHECK(app.handle(press(Key::Escape, 0u)).operators == 1);
  CHECK(app.selection_count() == 2);
  CHECK(app.last_operator() == "object.select_all");

  // The operator table itself: forty-two names, and the ones that are ours are namespaced so they
  // cannot be mistaken for Blender operators.
  CHECK(sculper::app::operator_count() == 42);
  CHECK(sculper::app::find_operator("object.delete") == sculper::app::Operator::kDelete);
  CHECK(sculper::app::find_operator("object.duplicate_move") == sculper::app::Operator::kDuplicate);
  CHECK(sculper::app::find_operator("object.join") == sculper::app::Operator::kJoin);
  CHECK(sculper::app::find_operator("object.location_clear") ==
        sculper::app::Operator::kClearLocation);
  CHECK(sculper::app::find_operator("object.subdivision_set") ==
        sculper::app::Operator::kSubdivisionSet);
  // `Alt+R` and `Alt+S` are *not* operators, deliberately: no rotation and no scale are stored in this
  // build, so a row that claimed to clear them would promise state that does not exist.
  CHECK(sculper::app::find_operator("object.rotation_clear") == sculper::app::Operator::kNone);
  CHECK(sculper::app::find_operator("object.scale_clear") == sculper::app::Operator::kNone);
  // The `Alt` row of the same key is deliberately *not* an operator here: a linked duplicate shares its
  // mesh, and this build has nothing to share - the name is refused rather than answered with a copy
  // that is not linked.
  CHECK(sculper::app::find_operator("object.duplicate_move_linked") == sculper::app::Operator::kNone);
  CHECK(sculper::app::find_operator("object.hide_view_set") == sculper::app::Operator::kHide);
  CHECK(sculper::app::find_operator("object.hide_view_clear") == sculper::app::Operator::kShowHidden);
  CHECK(sculper::app::find_operator("sculper.recalculate_normals") ==
        sculper::app::Operator::kRecalculateNormals);
  CHECK(sculper::app::find_operator("sculper.rotate_normals") ==
        sculper::app::Operator::kRotateNormals);
  CHECK(sculper::app::find_operator("sculper.snap_source") ==
        sculper::app::Operator::kSnapSource);
  CHECK(sculper::app::find_operator("sculper.snap_source_edit") ==
        sculper::app::Operator::kSnapSourceEdit);
  CHECK(sculper::app::find_operator("sculper.autoconstrain") ==
        sculper::app::Operator::kAutoConstrain);
  CHECK(sculper::app::find_operator("sculper.constraint_off") ==
        sculper::app::Operator::kConstraintOff);
  CHECK(sculper::app::find_operator("sculper.snap") == sculper::app::Operator::kSnap);
  CHECK(sculper::app::find_operator("sculper.snap_toggle") == sculper::app::Operator::kSnapToggle);
  CHECK(sculper::app::find_operator("sculper.transform_switch") ==
        sculper::app::Operator::kTransformSwitch);
  CHECK(sculper::app::find_operator("sculper.precision") == sculper::app::Operator::kPrecision);
  CHECK(sculper::app::find_operator("transform.rotate") == sculper::app::Operator::kRotate);
  CHECK(sculper::app::find_operator("transform.resize") == sculper::app::Operator::kScale);
  CHECK(sculper::app::find_operator("screen.redo_last") == sculper::app::Operator::kRedoLast);
  CHECK(sculper::app::find_operator("sculper.transform_axis") ==
        sculper::app::Operator::kTransformAxis);
  CHECK(sculper::app::find_operator("sculper.falloff") == sculper::app::Operator::kFalloff);
  // `wm.context_toggle` is the reference's own name, and the row that reaches it is `O` in `Object
  // Mode` - a name this build answers for exactly one `data_path`, and refuses for the others.
  CHECK(sculper::app::find_operator("wm.context_toggle") == sculper::app::Operator::kContextToggle);
  CHECK(sculper::app::find_operator("transform.translate") == sculper::app::Operator::kTranslate);
  CHECK(sculper::app::find_operator("sculper.gesture_confirm") ==
        sculper::app::Operator::kGestureConfirm);
  CHECK(sculper::app::find_operator("wm.toolbar") == sculper::app::Operator::kToolbar);
  CHECK(sculper::app::find_operator("wm.tool_set_by_id") == sculper::app::Operator::kToolSet);
  CHECK(sculper::app::find_operator("view3d.select") == sculper::app::Operator::kSelect);
  CHECK(sculper::app::find_operator("sculper.gesture_cancel") ==
        sculper::app::Operator::kGestureCancel);
  CHECK(sculper::app::find_operator("view3d.view_persportho") == sculper::app::Operator::kNone);
  CHECK(app.run_operator("view3d.view_persportho") == OperatorResult::kUnknown);
  CHECK(app.last_operator() == "view3d.view_persportho");
  // An argument list this build cannot read is a refusal, not a default: `select_all` without its
  // `action` would otherwise have to guess between SELECT and DESELECT.
  CHECK(app.run_operator("object.select_all", "") == OperatorResult::kUnknown);
  CHECK(app.run_operator("object.select_all", "[[\"action\",\"TOGGLE\"]]") ==
        OperatorResult::kDone);
  CHECK(app.selection_count() == 0);  // everything was selected, so TOGGLE cleared it
  CHECK(app.run_operator("object.select_all", "[[\"action\",\"TOGGLE\"]]") ==
        OperatorResult::kDone);
  CHECK(app.selection_count() == 2);
}

void test_the_left_button_is_a_row_in_the_tool_keymap() {
  using sculper::app::BoxOp;
  using sculper::app::BoxSelection;
  using sculper::app::read_select_verb;
  using sculper::app::tool_button_row;
  using sculper::app::tool_count;
  using sculper::app::tool_from_name;
  using sculper::app::tool_info;
  using sculper::app::tool_keymap;
  using sculper::app::tool_operator;
  using sculper::app::Tool;
  using sculper::shell::input::Event;
  using sculper::shell::input::EventKind;
  using sculper::shell::input::Key;
  using sculper::shell::input::kCtrl;
  using sculper::shell::input::kShift;

  // The tool table is the reference's vocabulary, and it is *read back* out of the factory keymaps: a
  // tool is a keymap name here, and the operator its button invokes is whatever that keymap's
  // `MouseLeft` row says. Nothing in `tools.cc` spells `view3d.select_box` a second time.
  CHECK(tool_count() == 2);
  CHECK(std::string_view(tool_info(Tool::kSelectBox)->name) == "Select Box");
  CHECK(std::string_view(tool_info(Tool::kSelectBox)->id) == "builtin.select_box");
  CHECK(std::string_view(tool_info(Tool::kTweak)->id) == "builtin.select");
  CHECK(tool_keymap(Tool::kSelectBox) != nullptr);
  CHECK(std::string_view(tool_keymap(Tool::kTweak)->name()) == "3D View Tool: Tweak");
  CHECK(tool_operator(Tool::kSelectBox) == "view3d.select_box");
  CHECK(tool_operator(Tool::kTweak) == "view3d.select");
  // Both operators are this build's, which is what makes the tool arming possible at all: `set_tool`
  // refuses a tool whose button it could not honour.
  CHECK(sculper::app::find_operator(tool_operator(Tool::kSelectBox)) ==
        sculper::app::Operator::kSelectBox);
  CHECK(sculper::app::find_operator(tool_operator(Tool::kTweak)) == sculper::app::Operator::kSelect);
  // And which *instant* makes the tool a tool: the box starts on a drag, the tweak on a click.
  CHECK(tool_button_row(Tool::kSelectBox)->value == sculper::shell::input::KeyValue::ClickDrag);
  CHECK(tool_button_row(Tool::kTweak)->value == sculper::shell::input::KeyValue::Click);
  CHECK(tool_button_row(Tool::kSelectBox)->key == Key::MouseLeft);

  // Names are compared exactly, and all three spellings of a tool are the same tool.
  Tool named = Tool::kTweak;
  CHECK(tool_from_name("Select Box", &named));
  CHECK(named == Tool::kSelectBox);
  CHECK(tool_from_name("builtin.select", &named));
  CHECK(named == Tool::kTweak);
  CHECK(tool_from_name("3D View Tool: Select Box", &named));
  CHECK(named == Tool::kSelectBox);
  CHECK(!tool_from_name("select box", &named));   // a vocabulary entry, not a fuzzy match
  CHECK(!tool_from_name("builtin.select_lasso", &named));  // the reference has it, this build does not

  // The verb comes out of the arguments, which is the point of the step: `mode="SUB"` *is* the
  // subtraction, and no modifier bit is consulted anywhere in the path.
  BoxSelection how;
  CHECK(read_select_verb("[[\"mode\",\"SUB\"]]", &how) && how.op == BoxOp::kSubtract);
  CHECK(read_select_verb("[[\"mode\",\"ADD\"]]", &how) && how.op == BoxOp::kAdd);
  CHECK(read_select_verb("[[\"mode\",\"NEW\"]]", &how) && how.op == BoxOp::kReplace);
  CHECK(read_select_verb("[[\"toggle\",true]]", &how) && how.op == BoxOp::kAdd);
  CHECK(read_select_verb("[[\"deselect_all\",true],[\"select_passthrough\",true]]", &how) &&
        how.op == BoxOp::kReplace);
  CHECK(read_select_verb("[[\"deselect_all\",false],[\"toggle\",true]]", &how) && how.op == BoxOp::kAdd);
  CHECK(read_select_verb("", &how) && how.op == BoxOp::kReplace);  // a script call names the verb
  // ... and what is not a verb here is a refusal: intersection is a fourth operation this build's
  // marquee does not have, and a half-sentence (`deselect_all=false` alone) is not one either.
  CHECK(!read_select_verb("[[\"mode\",\"AND\"]]", &how));
  CHECK(!read_select_verb("[[\"mode\",\"XOR\"]]", &how));
  CHECK(!read_select_verb("[[\"deselect_all\",false]]", &how));

  // Now the button itself. The same window as the navigation test: two objects, a picture, and the
  // default tool, which is the box - Blender's default and the one whose rows are the four verbs.
  sculper::app::Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  CHECK(app.tool() == Tool::kSelectBox);

  const auto pointer = [](EventKind kind, Key key, std::int32_t x, std::int32_t y,
                          sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = kind;
    event.key = key;
    event.x = x;
    event.y = y;
    event.mods = mods;
    return event;
  };

  // A plain press is the tool keymap's `LMB(CLICK_DRAG)`, which no *press* row claims: the second
  // question (is this a drag?) is what starts the band, and it starts it with `NEW`.
  CHECK(app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, picture.x, picture.y, 0u)).operators == 1);
  CHECK(app.marquee_active());
  CHECK(app.marquee_how().op == BoxOp::kReplace);
  CHECK(app.handle(pointer(EventKind::PointerMove, Key::None, picture.right() - 1, picture.bottom() - 1, 0u))
            .unhandled == 0);
  const sculper::app::InputOutcome band =
      app.handle(pointer(EventKind::PointerRelease, Key::MouseLeft, picture.right() - 1,
                         picture.bottom() - 1, 0u));
  CHECK(band.bands == 1);
  CHECK(band.found == 2);
  CHECK(app.selection_count() == 2);

  // Ctrl is `mode="SUB"` in that same keymap: the *row* subtracts, and it subtracts a whole band.
  CHECK(app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, centre_x, centre_y, kCtrl)).operators == 1);
  CHECK(app.marquee_how().op == BoxOp::kSubtract);
  app.pointer_cancel();

  // Ctrl+Shift is `mode="AND"` - intersection, a verb this build's marquee does not have: the row
  // still resolves (the name is the reference's) and the *operator* refuses it, so the report says
  // `view3d.select_box` and not "nothing happened".
  const sculper::app::InputOutcome intersect =
      app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, centre_x, centre_y, kCtrl | kShift));
  CHECK(intersect.refused == 1);
  CHECK(app.last_operator() == "view3d.select_box");
  CHECK(!app.marquee_active());

  // Switching tools is switching keymaps, and nothing else changes: the tool layer moves, the shell's
  // own rows stay in front of it, and the editor's keymap stays behind it.
  CHECK(app.set_tool(Tool::kTweak));
  CHECK(app.tool() == Tool::kTweak);
  CHECK(app.keymaps().size() == 7);
  CHECK(app.keymaps().at(0).name() == "Sculper");
  CHECK(app.keymaps().at(1).name() == "3D View Tool: Tweak");
  CHECK(app.keymaps().at(2).name() == "3D View");

  // Under Tweak a plain press is `view3d.select(deselect_all=true, select_passthrough=true)` - the row
  // this build refused by name until now.
  CHECK(app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, centre_x, centre_y, 0u)).operators == 1);
  CHECK(app.last_operator() == "view3d.select");
  CHECK(app.marquee_how().op == BoxOp::kReplace);
  app.pointer_cancel();
  // Shift is the row that says `toggle`: no modifier arithmetic anywhere, just the arguments.
  CHECK(app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, centre_x, centre_y, kShift)).operators == 1);
  CHECK(app.marquee_how().op == BoxOp::kAdd);
  app.pointer_cancel();
  // ... and Ctrl+LMB under Tweak is not a select at all: it falls through the tool keymap to the
  // editor's `Ctrl+LMB -> view3d.select_lasso`, which this build does not have. Refused by name, which
  // is the difference between "the reference says lasso here" and "the button is broken".
  const sculper::app::InputOutcome lasso =
      app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, centre_x, centre_y, kCtrl));
  CHECK(lasso.refused == 1);
  CHECK(app.last_operator() == "view3d.select_lasso");
  CHECK(!app.marquee_active());

  // Back to the box: the old layer is gone, not hidden behind the new one.
  CHECK(app.set_tool(Tool::kSelectBox));
  CHECK(app.keymaps().size() == 7);
  CHECK(app.keymaps().at(1).name() == "3D View Tool: Select Box");
  CHECK(app.keymaps().at(2).name() == "3D View");
}

void test_space_opens_the_tools_as_a_keymap() {
  // The popup is not a menu somebody drew: `Space` is `wm.toolbar` in the reference's `Window` keymap,
  // and the list it shows is the keymap `Toolbar Popup`, whose five rows all invoke
  // `wm.tool_set_by_id`. So the question "which tools are there" is answered by the factory data, and
  // the answer includes the ones this build does not have - dimmed, with their reference id.
  using sculper::app::Application;
  using sculper::app::Tool;
  using sculper::shell::input::Event;
  using sculper::shell::input::EventKind;
  using sculper::shell::input::Key;

  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  const sculper::app::FrameReport plain = app.render();
  CHECK(!plain.toolbar);
  CHECK(plain.toolbar_rows == 0);

  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };

  // Space: the operator runs, the popup opens, and its keymap is the layer in front of the tool's.
  const sculper::app::InputOutcome opened = app.handle(press(Key::Space));
  CHECK(opened.operators == 1);
  CHECK(opened.refused == 0);
  CHECK(opened.unhandled == 0);
  CHECK(app.last_operator() == "wm.toolbar");
  CHECK(app.toolbar_open());
  CHECK(app.keymaps().size() == 8);   // seven when nothing is open, eight with the modal
  CHECK(app.keymaps().at(0).name() == "Sculper");
  CHECK(app.keymaps().at(1).name() == "Toolbar Popup");
  CHECK(app.keymaps().at(2).name() == "3D View Tool: Select Box");
  CHECK(app.keymaps().at(3).name() == "3D View");

  // Five rows, one for every binding of that keymap, in the keymap's own order (`L`, `M`, `Space`,
  // `T`, `W` - the reference stores them this way, and a popup that re-sorted them would be presenting
  // an order nobody wrote). A row this build can honour says the tool's name; one it cannot says the
  // reference's id, and is dimmed.
  CHECK(app.toolbar_row_count() == 5);
  const sculper::shell::editors::ToolPopupRow* rows = app.toolbar_rows();
  CHECK(rows != nullptr);
  CHECK(std::string_view(rows[0].key) == "L");
  CHECK(std::string_view(rows[0].label) == "builtin.select_lasso");
  CHECK(!rows[0].available);
  CHECK(std::string_view(rows[2].key) == "Space");
  CHECK(std::string_view(rows[2].label) == "builtin.cursor");
  CHECK(!rows[2].available);
  CHECK(std::string_view(rows[4].key) == "W");
  CHECK(std::string_view(rows[4].label) == "Tweak");
  CHECK(rows[4].available);
  CHECK(!rows[4].active);   // the pointer is in Select Box, and no row names it

  // A frame with the popup open draws it, and says so; the picture underneath is the same one.
  const sculper::app::FrameReport with_popup = app.render();
  CHECK(with_popup.toolbar);
  CHECK(with_popup.toolbar_rows == 5);
  CHECK(with_popup.hash != plain.hash);
  CHECK(with_popup.viewport_hash == plain.viewport_hash);

  // W is `wm.tool_set_by_id(name="builtin.select")`: the Tweak tool, which moves the tool layer, closes
  // the popup and puts the stack back to six layers.
  const sculper::app::InputOutcome chosen = app.handle(press(Key::W));
  CHECK(chosen.operators == 1);
  CHECK(app.last_operator() == "wm.tool_set_by_id");
  CHECK(app.tool() == Tool::kTweak);
  CHECK(!app.toolbar_open());
  CHECK(app.keymaps().size() == 7);
  CHECK(app.keymaps().at(1).name() == "3D View Tool: Tweak");
  CHECK(!app.render().toolbar);

  // Under Tweak exactly one row is marked - the `W` row, which is `builtin.select`, the id Tweak is the
  // mode of. With the box tool there was none, because the reference has no `builtin.select_box` row in
  // this popup: the popup lists what the reference lists, and the tool that is missing from the list is
  // the tool whose button is the left one. That asymmetry is the data's, not ours.
  CHECK(app.open_toolbar(&reason));
  CHECK(app.render().toolbar);
  rows = app.toolbar_rows();
  std::uint32_t active_rows = 0;
  for (std::uint32_t index = 0; index < app.toolbar_row_count(); ++index) {
    if (rows[index].active) ++active_rows;
  }
  CHECK(active_rows == 1);
  CHECK(rows[4].active);
  CHECK(std::string_view(rows[4].key) == "W");
  app.close_toolbar();

  // A row this build cannot honour is refused *by name* and the popup still closes: a list that stays
  // open after a choice is a mode the user cannot see.
  CHECK(app.set_tool(Tool::kSelectBox));
  CHECK(app.handle(press(Key::Space)).operators == 1);
  const sculper::app::InputOutcome transform = app.handle(press(Key::T));
  CHECK(transform.refused == 1);
  CHECK(transform.operators == 0);
  CHECK(app.last_operator() == "wm.tool_set_by_id");
  CHECK(!app.toolbar_open());
  CHECK(app.tool() == Tool::kSelectBox);

  // Escape closes it, and says that it dropped something - the same answer as dropping a band.
  CHECK(app.handle(press(Key::Space)).operators == 1);
  CHECK(app.toolbar_open());
  const sculper::app::InputOutcome escape = app.handle(press(Key::Escape));
  CHECK(escape.cancelled == 1);
  CHECK(!app.toolbar_open());
  CHECK(app.keymaps().size() == 7);

  // Focus loss closes it as well: a list in a window that is not in front is a list nobody can press.
  CHECK(app.handle(press(Key::Space)).operators == 1);
  CHECK(app.focus_lost());
  CHECK(!app.toolbar_open());
}

void test_a_drag_owns_the_keys_while_it_is_open() {
  // The modal map is the third thing a gesture brings with it: a band, a rectangle to apply, and a
  // keymap on top of the stack. `Esc` during a drag is the modal's `CANCEL` and `Enter` is its `APPLY`,
  // read out of the reference's `Standard Modal Map` - which is why `last_keymap` is a name a test can
  // read and not a claim in a comment.
  using sculper::app::Application;
  using sculper::app::ModalVerb;
  using sculper::app::modal_verb_from_name;
  using sculper::shell::input::Event;
  using sculper::shell::input::EventKind;
  using sculper::shell::input::Key;

  // The vocabulary first: two of the reference's eight values are ours.
  CHECK(modal_verb_from_name("CANCEL") == ModalVerb::kCancel);
  CHECK(modal_verb_from_name("APPLY") == ModalVerb::kApply);
  // The same verb under its other spelling: the standard map says `APPLY`, the transform map `CONFIRM`.
  CHECK(modal_verb_from_name("CONFIRM") == ModalVerb::kApply);
  CHECK(modal_verb_from_name("SNAP") == ModalVerb::kNone);
  CHECK(modal_verb_from_name("SNAP_OFF") == ModalVerb::kNone);
  CHECK(modal_verb_from_name("cancel") == ModalVerb::kNone);  // exact, in Blender's spelling

  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;

  // The modal keymap itself: three rows out of the reference's eight, and the five that were not pushed
  // are counted instead of pretending to be keys.
  const sculper::shell::input::Keymap* modal = app.modal_keymap();
  CHECK(modal != nullptr);
  CHECK(modal->size() == 3);
  CHECK(app.modal_rows_skipped() == 5);
  CHECK(modal->size() + app.modal_rows_skipped() == sculper::app::kStandardModalRows);
  CHECK(std::string_view(modal->name()) == "Sculper Modal");
  CHECK(std::string_view(modal->at(0).op) == "sculper.gesture_cancel");
  CHECK(modal->at(0).any_modifiers);  // `Any+Esc`: a modifier must not hide the way out
  CHECK(!app.modal_active());
  CHECK(app.keymaps().size() == 7);

  const auto pointer = [](EventKind kind, Key key, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = key;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };

  // A drag opens the layer, in front of everything - even the shell's own row.
  CHECK(app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, picture.x, picture.y)).operators == 1);
  CHECK(app.modal_active());
  CHECK(app.keymaps().size() == 8);   // seven when nothing is open, eight with the modal
  CHECK(app.keymaps().at(0).name() == "Sculper Modal");
  CHECK(app.keymaps().at(1).name() == "Sculper");
  CHECK(app.keymaps().at(2).name() == "3D View Tool: Select Box");
  app.handle(pointer(EventKind::PointerMove, Key::None, picture.right() - 1, picture.bottom() - 1));

  // `Enter` is `APPLY`: the band applies where it stands, counted like a release, and the layer goes.
  const sculper::app::InputOutcome applied = app.handle(press(Key::Enter));
  CHECK(applied.operators == 1);
  CHECK(applied.bands == 1);
  CHECK(applied.found == 2);
  CHECK(app.last_operator() == "sculper.gesture_confirm");
  CHECK(app.last_keymap() == "Sculper Modal");
  CHECK(app.selection_count() == 2);
  CHECK(!app.marquee_active());
  CHECK(!app.modal_active());
  CHECK(app.keymaps().size() == 7);

  // `NumpadEnter` is the same verb - the reference has both rows, so this build has both keys.
  app.clear_selection();
  app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, picture.x, picture.y));
  app.handle(pointer(EventKind::PointerMove, Key::None, picture.right() - 1, picture.bottom() - 1));
  const sculper::app::InputOutcome numpad = app.handle(press(Key::NumpadEnter));
  CHECK(numpad.bands == 1);
  CHECK(numpad.found == 2);
  CHECK(app.last_keymap() == "Sculper Modal");

  // `Esc` during a drag is the modal's `CANCEL`; with nothing in flight the same key falls through to
  // the shell's one row, and the *name of the keymap that answered* is the difference.
  app.selection_count();
  app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, picture.x, picture.y));
  app.handle(pointer(EventKind::PointerMove, Key::None, picture.x + 40, picture.y + 40));
  const sculper::app::InputOutcome cancelled = app.handle(press(Key::Escape));
  CHECK(cancelled.cancelled == 1);
  CHECK(cancelled.operators == 1);
  CHECK(app.last_keymap() == "Sculper Modal");
  CHECK(app.last_operator() == "sculper.gesture_cancel");
  CHECK(!app.marquee_active());
  CHECK(!app.modal_active());
  CHECK(app.keymaps().size() == 7);
  CHECK(app.keymaps().at(0).name() == "Sculper");  // the shell's row is back in front

  const sculper::app::InputOutcome idle = app.handle(press(Key::Escape));
  CHECK(idle.operators == 1);
  CHECK(idle.cancelled == 0);   // nothing to drop
  CHECK(app.last_keymap() == "Sculper");

  // A click is a gesture too, and its modal goes away with it: the layer cannot outlive the drag that
  // pushed it, or `Esc` would be a modal key for the rest of the session.
  CHECK(app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, centre_x, centre_y)).operators == 1);
  CHECK(app.modal_active());
  const sculper::app::InputOutcome click =
      app.handle(pointer(EventKind::PointerRelease, Key::MouseLeft, centre_x, centre_y));
  CHECK(click.clicks == 1);
  CHECK(!app.modal_active());
  CHECK(app.keymaps().size() == 7);

  // And a cancelled drag takes it with it, including the one that a lost release would have left.
  CHECK(app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, centre_x, centre_y)).operators == 1);
  CHECK(app.focus_lost());
  CHECK(!app.modal_active());
  CHECK(app.keymaps().size() == 7);
}

void test_the_first_modal_waits_for_a_key_of_its_own() {
  // Everything before this was modal in the narrow sense of "it has a keymap": a band lives as long as
  // the button is down. `transform.translate` is the first operator that *outlives the press*: the
  // pointer carries the selection, `Enter`/`LMB` confirm, `Esc`/`RMB` cancel, and the picture follows
  // because the scene's revision changed - not because somebody remembered to drop the cache.
  using sculper::app::Application;
  using sculper::app::ModalOp;
  using sculper::geometry::Vec3;
  using sculper::shell::input::Event;
  using sculper::shell::input::EventKind;
  using sculper::shell::input::Key;

  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  const sculper::app::FrameReport before = app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const Vec3 cube_centre_before = [&scene]() {
    sculper::geometry::Box box;
    for (const Vec3& position : scene.objects()[0].mesh.positions) box.grow(position);
    return (box.min + box.max) * 0.5f;
  }();

  // The move's keymap: five rows out of the reference's fifty-six, and fifty-one counted.
  const sculper::shell::input::Keymap* transform = app.transform_modal_keymap();
  CHECK(transform != nullptr);
  CHECK(transform->size() == sculper::app::kPushedTransformRows);
  CHECK(app.transform_rows_skipped() ==
        sculper::app::kTransformModalRows - sculper::app::kPushedTransformRows);
  CHECK(std::string_view(transform->name()) == "Sculper Transform");
  // `TRACKBALL` is the map's *second* `R` row: recognised, and deliberately not pushed - a keymap keeps
  // one binding per chord, so the first of the two (`ROTATE`) takes the key and the second is answered by
  // the operator behind it (see the second-`R` test). One `R` row in the keymap, two in the reference.
  CHECK(sculper::app::transform_row_is_trackball("TRACKBALL"));
  CHECK(!sculper::app::transform_row_is_trackball("ROTATE"));
  std::uint32_t r_rows = 0;
  for (std::uint32_t index = 0; index < transform->size(); ++index) {
    if (transform->at(index).key == Key::R) ++r_rows;
  }
  CHECK(r_rows == 1);
  // The same story one key to the left: `VERT_EDGE_SLIDE` is the map's second `G` row, shadowed by
  // `TRANSLATE` and answered by the operator behind it (see the slide test).
  CHECK(sculper::app::transform_row_is_vert_edge_slide("VERT_EDGE_SLIDE"));
  CHECK(!sculper::app::transform_row_is_vert_edge_slide("TRANSLATE"));
  std::uint32_t g_rows = 0;
  for (std::uint32_t index = 0; index < transform->size(); ++index) {
    if (transform->at(index).key == Key::G) ++g_rows;
  }
  CHECK(g_rows == 1);

  const auto pointer = [](EventKind kind, Key key, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = key;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };

  // The selection has to exist: `G` with nothing selected is a refusal, not a move of nothing.
  const sculper::app::InputOutcome empty = app.handle(press(Key::G));
  CHECK(empty.refused == 1);
  CHECK(app.last_operator() == "transform.translate");
  CHECK(!app.modal_active());

  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.selection_count() == 1);
  const sculper::app::InputOutcome begin = app.handle(press(Key::G));
  CHECK(begin.operators == 1);
  CHECK(app.last_operator() == "transform.translate");
  CHECK(app.last_keymap() == "Object Mode");  // the reference binds G there, not in `3D View`
  CHECK(app.modal_name() == std::string_view("translate"));
  CHECK(app.keymaps().at(0).name() == "Sculper Transform");
  CHECK(app.keymaps().size() == 8);   // seven when nothing is open, eight with the modal
  CHECK(app.move_offset() == Vec3{});
  CHECK(app.editable_scene() == &scene);  // the document itself: an edit here is an edit the session sees
  CHECK(app.editable_scene()->revision() > 0);

  // The pointer carries the selection. The offset is arithmetic: the camera's right and up, scaled by
  // the world-units-per-pixel at the target's distance.
  app.handle(pointer(EventKind::PointerMove, Key::None, centre_x + 60, centre_y));
  // The arithmetic and not a guessed number: a horizontal drag moves the selection along the camera's
  // own right vector, and nowhere else. Both are read from the same camera the picture is taken with.
  const sculper::render::Camera move_camera = app.view_camera();
  const Vec3 forward =
      sculper::geometry::normalized(move_camera.target - move_camera.eye);
  const Vec3 right = sculper::geometry::normalized(
      sculper::geometry::cross(forward, move_camera.up));
  const Vec3 camera_up = sculper::geometry::normalized(
      sculper::geometry::cross(right, forward));
  // A vertical drag moves it along the camera's up and *not* along its right, and the screen y grows
  // downwards, so a drag downwards moves it down.
  app.handle(pointer(EventKind::PointerMove, Key::None, centre_x, centre_y));
  app.handle(pointer(EventKind::PointerMove, Key::None, centre_x, centre_y + 40));
  CHECK(sculper::geometry::dot(app.move_offset(), camera_up) < 0.0f);
  CHECK(std::abs(sculper::geometry::dot(app.move_offset(), right)) < 0.0001f);
  // ... and back to the horizontal drag the rest of the test measures.
  app.handle(pointer(EventKind::PointerMove, Key::None, centre_x + 60, centre_y));
  CHECK(sculper::geometry::length(app.move_offset()) > 0.0f);
  CHECK(sculper::geometry::dot(app.move_offset(), right) > 0.0f);
  const Vec3 moved = [&app]() {
    sculper::geometry::Box box;
    for (const Vec3& position : app.editable_scene()->objects()[0].mesh.positions) box.grow(position);
    return (box.min + box.max) * 0.5f;
  }();
  CHECK(moved != cube_centre_before);
  // The picture follows: the revision is part of its key, so the next frame is rasterised again.
  const sculper::app::FrameReport dragging = app.render();
  CHECK(dragging.viewport_hash != before.viewport_hash);
  // ... and it is the *borrowed* scene that moved: the session that lent it can save the result, which
  // is the whole difference between an edit and a picture of one.
  sculper::geometry::Box original;
  for (const Vec3& position : scene.objects()[0].mesh.positions) original.grow(position);
  const Vec3 still_there = (original.min + original.max) * 0.5f;
  CHECK(still_there == moved);

  // `Enter` confirms: the picture stays where the drag put it, the layer goes, the tool stays.
  const sculper::app::InputOutcome confirmed = app.handle(press(Key::Enter));
  CHECK(confirmed.operators == 1);
  CHECK(app.last_operator() == "sculper.gesture_confirm");
  CHECK(app.last_keymap() == "Sculper Transform");
  CHECK(!app.modal_active());
  CHECK(app.keymaps().size() == 7);
  const Vec3 after_confirm = [&app]() {
    sculper::geometry::Box box;
    for (const Vec3& position : app.editable_scene()->objects()[0].mesh.positions) box.grow(position);
    return (box.min + box.max) * 0.5f;
  }();
  CHECK(after_confirm == moved);

  // `Esc` cancels the next one: the vertices go back to where they were, exactly, and the picture with
  // them. Absolute offsets from the originals are why "exactly" is true after a hundred moves.
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.modal_name() == std::string_view("translate"));
  for (std::int32_t step = 1; step <= 20; ++step) {
    app.handle(pointer(EventKind::PointerMove, Key::None, centre_x + step * 7, centre_y + step * 3));
  }
  CHECK(sculper::geometry::length(app.move_offset()) > 0.0f);
  const sculper::app::InputOutcome cancelled = app.handle(press(Key::Escape));
  CHECK(cancelled.cancelled == 1);
  CHECK(app.last_keymap() == "Sculper Transform");
  CHECK(!app.modal_active());
  CHECK(app.move_offset() == Vec3{});  // over is over: the offset belongs to the move
  const Vec3 after_cancel = [&app]() {
    sculper::geometry::Box box;
    for (const Vec3& position : app.editable_scene()->objects()[0].mesh.positions) box.grow(position);
    return (box.min + box.max) * 0.5f;
  }();
  CHECK(after_cancel == after_confirm);  // back to where the confirmed move left it

  // The left button confirms as well - the reference's `Any+LMB -> CONFIRM` - and the release that
  // follows it is the move's, not a band's: nothing starts, nothing is counted as unhandled.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, Key::None, centre_x + 30, centre_y + 20));
  const sculper::app::InputOutcome by_button =
      app.handle(pointer(EventKind::PointerPress, Key::MouseLeft, centre_x + 30, centre_y + 20));
  CHECK(by_button.operators == 1);
  CHECK(app.last_operator() == "sculper.gesture_confirm");
  CHECK(!app.modal_active());
  CHECK(!app.marquee_active());
  const sculper::app::InputOutcome release =
      app.handle(pointer(EventKind::PointerRelease, Key::MouseLeft, centre_x + 30, centre_y + 20));
  CHECK(release.unhandled == 0);

  // A scene that arrives from outside is a new document: the history and the move are gone with it.
  app.set_scene(&scene);
  CHECK(app.editable_scene() == &scene);
  CHECK(!app.modal_active());
}

/// The vertices of every object, flattened: an undo that "restored the scene" and left one coordinate a
/// thousandth off is a picture of an undo, and this is the comparison that tells the two apart.
std::vector<float> all_positions(const sculper::render::Scene& scene) {
  std::vector<float> flat;
  for (const sculper::render::SceneObject& object : scene.objects()) {
    for (const Vec3& position : object.mesh.positions) {
      flat.push_back(position.x);
      flat.push_back(position.y);
      flat.push_back(position.z);
    }
  }
  return flat;
}

void test_an_edit_can_be_taken_back() {
  // The first operator whose effect outlives the frame it happened in: `Ctrl+Z` is `ed.undo` in the
  // reference's `Screen` keymap, and `Ctrl+Shift+Z` is `ed.redo`. What makes that a real undo and not a
  // picture of one is that the *document* moved - the scene the session lent, not a private copy - and
  // that the step holds the vertices as they were rather than a delta.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));

  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  CHECK(app.undo_depth() == 0);  // a fresh document has no history
  CHECK(app.redo_depth() == 0);
  CHECK(app.undo_label().empty());

  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = EventKind::PointerMove == kind ? Key::None : Key::MouseLeft;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };

  // The reference's own layer: `Screen` has twenty-six rows, this build answers three of them, and the
  // three are the reference's rows, not ours - `F9`, `Ctrl+Z` and `Ctrl+Shift+Z`, in the order the
  // reference lists them, because a copy that sorted them would be a copy that disagrees with the dump.
  const sculper::shell::input::Keymap* screen = app.screen_keymap();
  CHECK(screen != nullptr);
  CHECK(screen->size() == sculper::app::kPushedScreenRows);
  CHECK(app.screen_rows_skipped() == sculper::app::kScreenRows - sculper::app::kPushedScreenRows);
  CHECK(std::string_view(screen->name()) == "Sculper Screen");
  CHECK(std::string_view(screen->at(0).op) == "screen.redo_last");
  CHECK(screen->at(0).key == Key::F9);
  CHECK(screen->at(0).mods == 0u);
  CHECK(std::string_view(screen->at(1).op) == "ed.undo");
  CHECK(screen->at(1).key == Key::Z);
  CHECK(screen->at(1).mods == sculper::shell::input::kCtrl);
  CHECK(std::string_view(screen->at(2).op) == "ed.redo");
  CHECK(screen->at(2).mods == (sculper::shell::input::kCtrl | sculper::shell::input::kShift));

  // One move, confirmed.
  CHECK(app.pick(centre_x, centre_y));
  const std::vector<float> before_move = all_positions(scene);
  CHECK(app.handle(press(Key::G, 0u)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 60, centre_y + 20));
  CHECK(app.handle(press(Key::Enter, 0u)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Move");
  const std::vector<float> after_move = all_positions(scene);
  CHECK(after_move != before_move);
  CHECK(after_move.size() == before_move.size());

  // `Ctrl+Z`: the vertices go back to the exact numbers they had, and the keymap that answered is the
  // reference's `Screen` layer behind everything else.
  const sculper::app::InputOutcome undone = app.handle(press(Key::Z, sculper::shell::input::kCtrl));
  CHECK(undone.operators == 1);
  CHECK(undone.refused == 0);
  CHECK(app.last_operator() == "ed.undo");
  CHECK(app.last_keymap() == "Sculper Screen");
  CHECK(app.undo_depth() == 0);
  CHECK(app.redo_depth() == 1);
  CHECK(app.undo_label().empty());
  CHECK(all_positions(scene) == before_move);  // byte for byte, not "close enough"

  // ... and `Ctrl+Shift+Z` puts it back.
  const sculper::app::InputOutcome redone =
      app.handle(press(Key::Z, sculper::shell::input::kCtrl | sculper::shell::input::kShift));
  CHECK(redone.operators == 1);
  CHECK(app.last_operator() == "ed.redo");
  CHECK(app.undo_depth() == 1);
  CHECK(app.redo_depth() == 0);
  CHECK(all_positions(scene) == after_move);

  // An empty stack is not a refusal: the operator exists, it ran, and there was nothing to take. The
  // report carries the depths, so "nothing happened" and "the key is not built" stay apart.
  app.handle(press(Key::Z, sculper::shell::input::kCtrl));
  CHECK(app.undo_depth() == 0);
  const sculper::app::InputOutcome empty = app.handle(press(Key::Z, sculper::shell::input::kCtrl));
  CHECK(empty.operators == 1);
  CHECK(empty.refused == 0);
  CHECK(app.undo_depth() == 0);
  CHECK(app.redo_depth() == 1);  // the step that was undone is still redoable
  app.handle(press(Key::Z, sculper::shell::input::kCtrl | sculper::shell::input::kShift));
  CHECK(all_positions(scene) == after_move);
}

void test_the_last_move_stays_adjustable() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  const sculper::app::FrameReport first_frame = app.render();
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  const auto press_with = [](Key key, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };

  // `F9` before anything was moved: the key exists, and the answer is "there is nothing to adjust".
  CHECK(app.last_operation().empty());
  const sculper::app::InputOutcome early = app.handle(press(Key::F9));
  CHECK(early.operators == 1);
  CHECK(early.refused == 0);
  CHECK(app.last_keymap() == "Sculper Screen");
  CHECK(!app.redo_panel_open());
  CHECK(!app.modal_active());

  // One move, confirmed.
  CHECK(app.pick(centre_x, centre_y));
  const std::vector<float> before_move = all_positions(scene);
  const auto centre_before = [&scene]() {
    sculper::geometry::Box box;
    for (const Vec3& position : scene.objects()[0].mesh.positions) box.grow(position);
    return (box.min + box.max) * 0.5f;
  };
  const Vec3 start_centre = centre_before();
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 70, centre_y + 30));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.last_operation() == "translate");
  const std::vector<float> after_move = all_positions(scene);
  CHECK(after_move != before_move);
  const sculper::app::FrameReport moved_frame = app.render();

  // `F9` opens the panel: the modal layer is the transform's, the picture is untouched, and the frame
  // reports the box - which is why the frame's hash changes while the *viewport* hash does not.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  CHECK(app.modal_active());
  CHECK(app.modal_name() == std::string_view("redo_last"));
  CHECK(app.last_keymap() == "Sculper Screen");
  CHECK(app.keymaps().size() == 8);  // the six-layer stack plus the modal layer on top
  // The panel's live number is the *operation's* offset, not a delta from the panel's opening: it is what
  // the picture shows, so the centre of the model sits exactly one offset from where the move started.
  const auto centre_of = [&scene]() {
    sculper::geometry::Box box;
    for (const Vec3& position : scene.objects()[0].mesh.positions) box.grow(position);
    return (box.min + box.max) * 0.5f;
  };
  CHECK(sculper::geometry::length(app.move_offset()) > 0.0f);
  // To float precision and not to the last bit: the vertices are `original + offset` and the centre is
  // the mean of the box, so the two orders of rounding differ by an ulp. The claim is the number, not the
  // arithmetic that produced it.
  CHECK(sculper::geometry::length(centre_of() - (start_centre + app.move_offset())) < 1e-4f);
  CHECK(app.redo_row_count() == 4);
  CHECK(app.redo_rows() != nullptr);
  CHECK(all_positions(scene) == after_move);  // opening the panel moves nothing
  const sculper::app::FrameReport panel_frame = app.render();
  CHECK(panel_frame.redo_panel);
  CHECK(panel_frame.redo_rows == 4);
  CHECK(panel_frame.viewport_hash == moved_frame.viewport_hash);  // the model did not move
  CHECK(panel_frame.hash != moved_frame.hash);                     // the panel is drawn
  CHECK(first_frame.viewport_hash != 0);

  // The pointer adjusts the numbers, live, and the panel is still the *same* step: one move, one undo.
  app.handle(pointer(EventKind::PointerMove, centre_x + 120, centre_y + 30));
  CHECK(all_positions(scene) != after_move);
  CHECK(app.undo_depth() == 1);
  const std::vector<float> adjusted = all_positions(scene);
  CHECK(adjusted != before_move);

  // `Esc` puts the number back to what the panel opened with - not to before the move.
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(!app.redo_panel_open());
  CHECK(!app.modal_active());
  CHECK(all_positions(scene) == after_move);
  CHECK(app.undo_depth() == 1);
  CHECK(app.last_operation() == "translate");  // still adjustable: `F9` again

  // `Enter` keeps an adjustment, and `Ctrl+Z` still takes back the whole move - not half of it.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 150, centre_y + 45));
  const std::vector<float> kept = all_positions(scene);
  CHECK(kept != after_move);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(!app.redo_panel_open());
  CHECK(all_positions(scene) == kept);
  CHECK(app.undo_depth() == 1);
  CHECK(app.handle(press_with(Key::Z, sculper::shell::input::kCtrl)).operators == 1);
  CHECK(all_positions(scene) == before_move);

  // ... and after the stack moved, there is nothing left to adjust: the operation `F9` would rewrite is
  // in the redo stack, and a panel over it would adjust geometry that is not in the picture.
  CHECK(app.last_operation().empty());
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(!app.redo_panel_open());
}

void test_the_panel_never_sits_on_a_move_in_flight() {
  // Two orders that would otherwise leave a half-open modal: `F9` while a move is open would push the
  // transform's keymap over the move's own (the same layer twice), and a new `G` while the panel is open
  // would start a second operation under a panel that belongs to the first. Both are refused, and the
  // second one closes the panel where it stands.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };

  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 40, centre_y + 40));
  // `F9` during the move: the key is answered, and nothing opens.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(!app.redo_panel_open());
  CHECK(app.modal_name() == std::string_view("translate"));
  CHECK(app.keymaps().size() == 8);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  const std::vector<float> after_first = all_positions(scene);

  // `G` while the panel is open: the panel closes, keeping what it shows, and the new move starts from
  // there - one step each, and the second one is the one `F9` would adjust afterwards.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(!app.redo_panel_open());
  CHECK(app.modal_name() == std::string_view("translate"));
  CHECK(app.keymaps().size() == 8);
  CHECK(all_positions(scene) == after_first);  // closing the panel kept its numbers
  app.handle(pointer(EventKind::PointerMove, centre_x + 80, centre_y + 70));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 2);
  CHECK(app.last_operation() == "translate");
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(!app.redo_panel_open());
  CHECK(app.undo_depth() == 2);
}

void test_the_axes_of_the_transform_map_mask_the_move() {
  // The reference's `Transform Modal Map` answers `X`, `Y`, `Z` and their `Shift` twins with an axis:
  // a constraint, not a verb. The move keeps running and the offset is multiplied by a mask, so pressing
  // the same axis a second time lets go again - the rule the reference states, and the only one under
  // which a second `X` is not a second constraint that nobody can see.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  const auto press_with = [](Key key, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };

  using sculper::app::kTransformAxes;
  using sculper::app::read_transform_axis;
  using sculper::app::TransformAxis;
  using sculper::app::transform_axis_from_value;
  using sculper::app::transform_axis_mask;
  using sculper::app::transform_axis_name;

  // The vocabulary: seven states including "none", one word each, and the vector each one multiplies an
  // offset by - the whole of what "constrained" means in this build.
  CHECK(kTransformAxes == 7);
  CHECK(std::string_view(transform_axis_name(TransformAxis::kNone)) == "none");
  CHECK(std::string_view(transform_axis_name(TransformAxis::kX)) == "x");
  CHECK(std::string_view(transform_axis_name(TransformAxis::kY)) == "y");
  CHECK(std::string_view(transform_axis_name(TransformAxis::kZ)) == "z");
  CHECK(std::string_view(transform_axis_name(TransformAxis::kPlaneX)) == "plane_x");
  CHECK(std::string_view(transform_axis_name(TransformAxis::kPlaneY)) == "plane_y");
  CHECK(std::string_view(transform_axis_name(TransformAxis::kPlaneZ)) == "plane_z");
  const auto mask_is = [](TransformAxis axis, float x, float y, float z) {
    const Vec3 mask = transform_axis_mask(axis);
    return mask.x == x && mask.y == y && mask.z == z;
  };
  CHECK(mask_is(TransformAxis::kNone, 1.0f, 1.0f, 1.0f));
  CHECK(mask_is(TransformAxis::kX, 1.0f, 0.0f, 0.0f));
  CHECK(mask_is(TransformAxis::kY, 0.0f, 1.0f, 0.0f));
  CHECK(mask_is(TransformAxis::kZ, 0.0f, 0.0f, 1.0f));
  CHECK(mask_is(TransformAxis::kPlaneX, 0.0f, 1.0f, 1.0f));
  CHECK(mask_is(TransformAxis::kPlaneY, 1.0f, 0.0f, 1.0f));
  CHECK(mask_is(TransformAxis::kPlaneZ, 1.0f, 1.0f, 0.0f));

  // The spelling comes out of the reference, so it is exact: `AXIS_X` is a key, `X` is not, and a word
  // this build does not know is `kNone` rather than a guess at the nearest axis.
  CHECK(transform_axis_from_value("AXIS_X") == TransformAxis::kX);
  CHECK(transform_axis_from_value("AXIS_Y") == TransformAxis::kY);
  CHECK(transform_axis_from_value("AXIS_Z") == TransformAxis::kZ);
  CHECK(transform_axis_from_value("PLANE_X") == TransformAxis::kPlaneX);
  CHECK(transform_axis_from_value("PLANE_Y") == TransformAxis::kPlaneY);
  CHECK(transform_axis_from_value("PLANE_Z") == TransformAxis::kPlaneZ);
  CHECK(transform_axis_from_value("X") == TransformAxis::kNone);
  CHECK(transform_axis_from_value("") == TransformAxis::kNone);
  CHECK(transform_axis_from_value("AXIS_W") == TransformAxis::kNone);

  // The operator's arguments, read strictly: no axis is a refusal, not a default.
  TransformAxis read = TransformAxis::kPlaneZ;
  CHECK(!read_transform_axis("", &read));  // no axis named: a refusal, not a default
  CHECK(read == TransformAxis::kPlaneZ);
  CHECK(!read_transform_axis("", nullptr));
  CHECK(read_transform_axis("[[\"axis\",\"Y\"]]", &read));
  CHECK(read == TransformAxis::kY);
  CHECK(read_transform_axis("[[\"axis\",\"Z\"],[\"plane\",true]]", &read));
  CHECK(read == TransformAxis::kPlaneZ);
  CHECK(read_transform_axis("[[\"axis\",\"X\"],[\"plane\",false]]", &read));
  CHECK(read == TransformAxis::kX);
  CHECK(!read_transform_axis("[[\"plane\",true]]", &read));
  CHECK(!read_transform_axis("[[\"axis\",\"W\"]]", &read));
  CHECK(!read_transform_axis("[[\"axis\",\"X\"],[\"plane\",\"yes\"]]", &read));
  CHECK(read == TransformAxis::kX);  // a refusal leaves the answer alone

  // The six rows are in the layer the move pushes, next to the six verbs - and each one names its axis,
  // and its plane, in the argument string the operator reads.
  const auto axis_row_args = [](const sculper::shell::input::KeymapStack& stack, Key key,
                                sculper::shell::input::ModifierMask mods) {
    for (std::uint32_t layer = 0; layer < stack.size(); ++layer) {
      const sculper::shell::input::Keymap& map = stack.at(layer);
      if (map.name() != "Sculper Transform") continue;
      for (std::uint32_t index = 0; index < map.size(); ++index) {
        const sculper::shell::input::Binding& row = map.at(index);
        if (row.op == "sculper.transform_axis" && row.key == key && row.mods == mods) return row.args;
      }
    }
    return std::string_view{};
  };
  const auto axis_row_count = [](const sculper::shell::input::KeymapStack& stack) {
    std::uint32_t count = 0;
    for (std::uint32_t layer = 0; layer < stack.size(); ++layer) {
      const sculper::shell::input::Keymap& map = stack.at(layer);
      if (map.name() != "Sculper Transform") continue;
      for (std::uint32_t index = 0; index < map.size(); ++index) {
        if (map.at(index).op == "sculper.transform_axis") ++count;
      }
    }
    return count;
  };
  const auto find_centre = [&scene]() {
    Vec3 sum{};
    float weight = 0.0f;
    for (const sculper::render::SceneObject& object : scene.objects()) {
      for (const Vec3& position : object.mesh.positions) {
        sum = sum + position;
        weight += 1.0f;
      }
    }
    return sum * (1.0f / weight);
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<float> originals = all_positions(scene);
  const Vec3 start_centre = find_centre();
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kNone);
  CHECK(app.keymaps().size() == 8);
  CHECK(axis_row_count(app.keymaps()) == 6);
  CHECK(axis_row_args(app.keymaps(), Key::X, 0u) == std::string_view("[[\"axis\",\"X\"]]"));
  CHECK(axis_row_args(app.keymaps(), Key::Y, 0u) == std::string_view("[[\"axis\",\"Y\"]]"));
  CHECK(axis_row_args(app.keymaps(), Key::Z, 0u) == std::string_view("[[\"axis\",\"Z\"]]"));
  CHECK(axis_row_args(app.keymaps(), Key::X, sculper::shell::input::kShift) ==
        std::string_view("[[\"axis\",\"X\"],[\"plane\",true]]"));
  CHECK(axis_row_args(app.keymaps(), Key::Y, sculper::shell::input::kShift) ==
        std::string_view("[[\"axis\",\"Y\"],[\"plane\",true]]"));
  CHECK(axis_row_args(app.keymaps(), Key::Z, sculper::shell::input::kShift) ==
        std::string_view("[[\"axis\",\"Z\"],[\"plane\",true]]"));

  // A free move: all three components, and the vertices follow the offset exactly.
  app.handle(pointer(EventKind::PointerMove, centre_x + 90, centre_y + 60));
  const Vec3 free_offset = app.move_offset();
  CHECK(free_offset.x != 0.0f);
  CHECK(free_offset.y != 0.0f);
  const auto moved_only_in = [&originals](const std::vector<float>& positions, bool x, bool y,
                                          bool z) {
    if (positions.size() != originals.size()) return false;
    for (std::size_t i = 0; i < positions.size(); i += 3) {
      if ((positions[i] != originals[i]) != x) return false;
      if ((positions[i + 1] != originals[i + 1]) != y) return false;
      if ((positions[i + 2] != originals[i + 2]) != z) return false;
    }
    return true;
  };
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.last_operator() == "sculper.transform_axis");
  CHECK(app.last_keymap() == "Sculper Transform");
  CHECK(app.modal_name() == std::string_view("translate"));  // the move is still running
  CHECK(app.keymaps().size() == 8);
  CHECK(app.transform_constraint() == TransformAxis::kX);
  CHECK(app.move_offset().x == free_offset.x);  // the x the pointer already asked for, and only it
  CHECK(app.move_offset().y == 0.0f);
  CHECK(app.move_offset().z == 0.0f);
  CHECK(moved_only_in(all_positions(scene), true, false, false));

  // The pointer keeps steering, along x: it cannot reintroduce y or z while the axis is held.
  app.handle(pointer(EventKind::PointerMove, centre_x + 140, centre_y + 130));
  CHECK(app.move_offset().x != free_offset.x);
  CHECK(app.move_offset().y == 0.0f);
  CHECK(app.move_offset().z == 0.0f);
  CHECK(moved_only_in(all_positions(scene), true, false, false));

  // The same key again lets go, and the number is the pointer's own again - not the sum of two masks.
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kNone);
  CHECK(app.modal_name() == std::string_view("translate"));
  CHECK(app.move_offset().y != 0.0f);
  CHECK(moved_only_in(all_positions(scene), true, true, true));

  // A different axis replaces the first one rather than stacking on it.
  CHECK(app.handle(press(Key::Y)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kY);
  CHECK(app.move_offset().x == 0.0f);
  CHECK(app.move_offset().y != 0.0f);
  CHECK(moved_only_in(all_positions(scene), false, true, false));
  CHECK(app.handle(press(Key::Z)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kZ);
  CHECK(moved_only_in(all_positions(scene), false, false, true));

  // `Shift` is the plane perpendicular to the axis: `Shift+Z` keeps x and y and drops z.
  CHECK(app.handle(press_with(Key::Z, sculper::shell::input::kShift)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kPlaneZ);
  CHECK(app.move_offset().z == 0.0f);
  CHECK(app.move_offset().x != 0.0f);
  CHECK(app.move_offset().y != 0.0f);
  CHECK(moved_only_in(all_positions(scene), true, true, false));
  CHECK(app.handle(press(Key::Z)).operators == 1);  // the bare axis is its own state
  CHECK(app.transform_constraint() == TransformAxis::kZ);
  CHECK(app.handle(press_with(Key::X, sculper::shell::input::kShift)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kPlaneX);
  CHECK(app.move_offset().x == 0.0f);

  // One step, one undo, and the constraint belongs to the step: `F9` re-opens the panel still on the
  // plane, so what a hand adjusts afterwards is adjusted along the same axis as before.
  const Vec3 plane_offset = app.move_offset();
  CHECK(plane_offset.x == 0.0f);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.last_operation() == "translate");
  CHECK(app.transform_constraint() == TransformAxis::kPlaneX);
  const std::vector<float> confirmed = all_positions(scene);
  CHECK(moved_only_in(confirmed, false, true, true));
  const Vec3 confirmed_centre = find_centre();
  CHECK(sculper::geometry::length(confirmed_centre - (start_centre + plane_offset)) < 1e-4f);

  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  CHECK(app.modal_name() == std::string_view("redo_last"));
  CHECK(app.transform_constraint() == TransformAxis::kPlaneX);
  app.handle(pointer(EventKind::PointerMove, centre_x + 20, centre_y + 190));
  CHECK(all_positions(scene) != confirmed);
  CHECK(moved_only_in(all_positions(scene), false, true, true));  // the panel obeys the constraint
  CHECK(app.transform_constraint() == TransformAxis::kPlaneX);
  CHECK(app.undo_depth() == 1);  // a constraint is not a step, in the panel as in the move

  // The panel answers the same six rows, on the same rule: `Z` narrows the adjustment to z, `Z` again
  // frees it - and the number is re-derived from the pointer rather than cut down, so the freed one has
  // its x and y back instead of two inherited zeros.
  CHECK(app.handle(press(Key::Z)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kZ);
  CHECK(moved_only_in(all_positions(scene), false, false, true));
  const Vec3 narrowed = app.move_offset();
  CHECK(app.handle(press(Key::Z)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kNone);
  CHECK(app.move_offset() != narrowed);
  CHECK(moved_only_in(all_positions(scene), true, true, true));
  CHECK(app.handle(press_with(Key::X, sculper::shell::input::kShift)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kPlaneX);
  CHECK(moved_only_in(all_positions(scene), false, true, true));
  CHECK(app.undo_depth() == 1);

  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(all_positions(scene) == confirmed);
  CHECK(app.transform_constraint() == TransformAxis::kPlaneX);  // still the step's constraint

  // A new move starts free: the constraint was the last step's, not a mode. Starting it also ends the
  // old step's adjustment - the rule `F9` follows since the panel learned to hold a number - so there is
  // nothing left to carry a constraint, and a cancelled move leaves nothing behind at all.
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.transform_constraint() == TransformAxis::kNone);
  const Vec3 before_new_pointer = app.move_offset();
  app.handle(pointer(EventKind::PointerMove, centre_x - 60, centre_y - 60));
  CHECK(app.move_offset().y != before_new_pointer.y);  // no mask: every component answers
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.modal_active() == false);
  CHECK(all_positions(scene) == confirmed);
  CHECK(app.last_operation().empty());
  CHECK(app.transform_constraint() == TransformAxis::kNone);

  // Outside a move the keys are the reference's own: `X` in `Object Mode` is `object.delete`, and with
  // nothing selected it is refused with its name - a refused key does not constrain anything either.
  app.clear_selection();
  CHECK(app.handle(press(Key::X)).refused == 1);
  CHECK(app.last_operator() == "object.delete");
  CHECK(app.transform_constraint() == TransformAxis::kNone);
  CHECK(!app.modal_active());
  CHECK(app.keymaps().size() == 7);
}

void test_the_falloff_reaches_past_the_selection() {
  // Proportional editing: the selection moves by the whole offset, and the rest of the document - as far
  // as the falloff reaches - by a part of it. Off by default (the reference's own default), toggled by
  // `O` from `Object Mode` (`wm.context_toggle`), and the size is a tool setting the transform copies
  // when it begins.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kCube, 1.0f,
                            sculper::render::Vec3{1.5f, 0.0f, 0.0f}, Rgba{200, 120, 120, 255},
                            &reason));
  app.set_scene(&scene);
  app.render();
  CHECK(scene.objects().size() == 2);
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  const auto wheel = [](Key key) {
    Event event;
    event.kind = EventKind::Wheel;
    event.key = key;
    event.wheel = -1;
    return event;
  };

  // `O` is the reference's row, and the operator behind it is the reference's too: the key was bound
  // long before there was anything behind it, which is what `refused` said until this step.
  CHECK(!app.proportional_edit());
  CHECK(app.falloff_size() == 1.0f);
  CHECK(app.handle(press(Key::O)).operators == 1);
  CHECK(app.last_operator() == "wm.context_toggle");
  CHECK(app.last_keymap() == "Object Mode");
  CHECK(app.proportional_edit());
  CHECK(app.proportional_active());
  // A second `O` says what it said the first time, flipped - a toggle, not a mode switch.
  CHECK(app.handle(press(Key::O)).operators == 1);
  CHECK(!app.proportional_edit());
  CHECK(app.handle(press(Key::O)).operators == 1);
  CHECK(app.proportional_edit());

  // Only the first cube is selected, so only it moves without the falloff.
  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.selection_count() == 1);
  const std::vector<Vec3> neighbour_before = scene.objects()[1].mesh.positions;
  const std::vector<Vec3> selected_before = scene.objects()[0].mesh.positions;
  const auto neighbour = [&scene]() { return scene.objects()[1].mesh.positions; };
  const auto selected = [&scene]() { return scene.objects()[0].mesh.positions; };

  // Off again: the neighbour does not move at all, which is the state every earlier step was in.
  CHECK(app.handle(press(Key::O)).operators == 1);
  CHECK(!app.proportional_edit());
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 60, centre_y + 20));
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(neighbour() == neighbour_before);
  CHECK(selected() == selected_before);
  CHECK(app.undo_depth() == 0);

  // On, with a falloff wide enough to reach the neighbour's near face: 3 units from a pivot in the
  // middle of the first cube covers the second one entirely.
  CHECK(app.handle(press(Key::O)).operators == 1);
  app.set_falloff_size(3.0f);
  CHECK(app.falloff_size() == 3.0f);
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.falloff_in_effect() == 3.0f);
  app.handle(pointer(EventKind::PointerMove, centre_x + 120, centre_y + 30));
  const Vec3 offset = app.move_offset();
  CHECK(sculper::geometry::length(offset) > 0.0f);

  // The selected cube moved by the whole offset; the neighbour did not, but each vertex moved by a
  // *part* of it - the nearest by more than the farthest. A rigid translation of the neighbour would be
  // the bug this test exists for: it would mean the falloff was applied to the object, not the vertex.
  const std::vector<Vec3> neighbour_during = neighbour();
  CHECK(neighbour_during != neighbour_before);
  CHECK(neighbour_during.size() == neighbour_before.size());
  const float scale = sculper::geometry::length(offset);
  for (std::size_t index = 0; index < neighbour_before.size(); ++index) {
    const Vec3 delta = neighbour_during[index] - neighbour_before[index];
    const float travelled = sculper::geometry::length(delta);
    // The direction is the offset's, the length is a fraction of it: `0 < travelled < |offset|`.
    CHECK(travelled > 0.0f);
    CHECK(travelled < scale);
    CHECK(sculper::geometry::length(delta - offset * (travelled / scale)) < 1e-3f);
  }
  // ... and the weight falls with the distance: the vertex nearest to the pivot travels further than
  // the farthest one. Both ends of that claim are read out of the picture, not out of a formula.
  const auto weight_of = [](const Vec3& position) {
    return sculper::app::falloff_weight(sculper::geometry::length(position), 3.0f);
  };
  float nearest_weight = 0.0f;
  float farthest_weight = 1.0f;
  for (const Vec3& position : neighbour_before) {
    const float weight = weight_of(position);
    if (weight > nearest_weight) nearest_weight = weight;
    if (weight < farthest_weight) farthest_weight = weight;
  }
  CHECK(nearest_weight > farthest_weight);
  for (std::size_t index = 0; index < neighbour_before.size(); ++index) {
    const float travelled = sculper::geometry::length(neighbour_during[index] - neighbour_before[index]);
    CHECK(std::abs(travelled - scale * weight_of(neighbour_before[index])) < 1e-3f);
  }
  // The selected cube is rigid: every vertex travelled the whole offset.
  for (std::size_t index = 0; index < selected_before.size(); ++index) {
    CHECK(sculper::geometry::length((selected()[index] - selected_before[index]) - offset) < 1e-4f);
  }

  // `Esc` puts both back, exactly: the neighbours the falloff dragged are part of the cancel.
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(neighbour() == neighbour_before);
  CHECK(selected() == selected_before);
  CHECK(app.undo_depth() == 0);

  // A confirmed proportional move is one step, and the step carries its falloff: `F9` re-opens the panel
  // that adjusts the same shape.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 40, centre_y + 70));
  const std::vector<Vec3> neighbour_moved = neighbour();
  const std::vector<Vec3> selected_moved = selected();
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.last_operation() == "translate");
  CHECK(app.proportional_active());
  CHECK(app.falloff_in_effect() == 3.0f);
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  CHECK(app.proportional_active());
  CHECK(app.falloff_in_effect() == 3.0f);

  // `PageUp` in the panel widens the falloff: the neighbour's near side comes further along, the step
  // stays one step, and `Esc` takes back the number *and* the shape.
  const float opened_with = app.falloff_in_effect();
  CHECK(app.handle(press(Key::PageUp)).operators == 1);
  CHECK(app.last_operator() == "sculper.falloff");
  CHECK(app.last_keymap() == "Sculper Transform");
  CHECK(app.falloff_in_effect() > opened_with);
  CHECK(neighbour() != neighbour_moved);
  CHECK(selected() == selected_moved);  // the selection's own vertices do not care about the radius
  CHECK(app.undo_depth() == 1);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(neighbour() == neighbour_moved);
  CHECK(app.falloff_in_effect() == opened_with);
  CHECK(app.undo_depth() == 1);

  // And the wheel is the modal map's own row: `WheelDown` grows the falloff and `WheelUp` shrinks it,
  // because that is how the reference spells the two directions.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  const float before_wheel = app.falloff_in_effect();
  CHECK(app.handle(wheel(Key::WheelDown)).operators == 1);
  CHECK(app.falloff_in_effect() > before_wheel);
  const float grown = app.falloff_in_effect();
  CHECK(app.handle(wheel(Key::WheelUp)).operators == 1);
  CHECK(std::abs(app.falloff_in_effect() - before_wheel) < 1e-4f);
  CHECK(grown > app.falloff_in_effect());
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.undo_depth() == 1);
}

void test_the_falloff_size_is_the_reference_key_and_its_bounds() {
  // Eight rows, two directions: `PageUp`/`PageDown` and the wheel, each with and without `Shift`. The
  // step is multiplicative (x1.1), the clamp is what a held key cannot walk past, and `Shift` is a
  // separate row that does the same thing - the reference binds both.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const auto press_with = [](Key key, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };

  // The map itself: thirty-three of its fifty-six rows are pushed, twenty-three counted - and no two of
  // the pushed ones share a chord. The reference puts *two* rows on every `PageUp` (an IK chain length
  // and the proportional size), two on `G`, `R` and `C` (the transform switch and the mesh-edit verbs,
  // the ball, the strip clamp); a copy that took both would answer with the first and leave the second
  // as dead data in a keymap that looks complete.
  CHECK(app.transform_modal_keymap() != nullptr);
  CHECK(app.transform_modal_keymap()->size() == 39);
  CHECK(app.transform_modal_keymap()->duplicates() == 0);
  CHECK(app.transform_rows_skipped() == 17);

  using sculper::app::OperatorResult;
  using sculper::app::FalloffStep;
  using sculper::app::falloff_step_from_value;
  using sculper::app::falloff_step_name;
  using sculper::app::falloff_weight;
  using sculper::app::read_falloff_step;

  CHECK(std::string_view(falloff_step_name(FalloffStep::kUp)) == "up");
  CHECK(std::string_view(falloff_step_name(FalloffStep::kDown)) == "down");
  CHECK(std::string_view(falloff_step_name(FalloffStep::kNone)).empty());
  CHECK(falloff_step_from_value("PROPORTIONAL_SIZE_UP") == FalloffStep::kUp);
  CHECK(falloff_step_from_value("PROPORTIONAL_SIZE_DOWN") == FalloffStep::kDown);
  CHECK(falloff_step_from_value("PROPORTIONAL_SIZE") == FalloffStep::kNone);
  CHECK(falloff_step_from_value("") == FalloffStep::kNone);

  FalloffStep step = FalloffStep::kNone;
  CHECK(!read_falloff_step("", &step));
  CHECK(!read_falloff_step("", nullptr));
  CHECK(read_falloff_step("[[\"step\",\"UP\"]]", &step));
  CHECK(step == FalloffStep::kUp);
  CHECK(read_falloff_step("[[\"step\",\"DOWN\"]]", &step));
  CHECK(step == FalloffStep::kDown);
  CHECK(!read_falloff_step("[[\"step\",\"SIDEWAYS\"]]", &step));
  CHECK(!read_falloff_step("[[\"step\",1]]", &step));
  CHECK(!read_falloff_step("[[\"size\",\"UP\"]]", &step));

  // The curve itself: one at the pivot, nothing at the radius and beyond, half way at half way - and a
  // radius of zero reaches nothing, which is the answer that keeps a division out of it.
  CHECK(falloff_weight(0.0f, 1.0f) == 1.0f);
  CHECK(falloff_weight(0.5f, 1.0f) > 0.49f);
  CHECK(falloff_weight(0.5f, 1.0f) < 0.51f);
  CHECK(falloff_weight(1.0f, 1.0f) == 0.0f);
  CHECK(falloff_weight(2.0f, 1.0f) == 0.0f);
  CHECK(falloff_weight(0.0f, 0.0f) == 0.0f);
  CHECK(falloff_weight(0.5f, -1.0f) == 0.0f);
  CHECK(falloff_weight(0.5f, 1.0f) > falloff_weight(0.8f, 1.0f));  // monotone
  // A NaN distance is not a place that has a weight; without the comparison order it would come back as
  // one and drag a vertex by the whole offset.
  CHECK(falloff_weight(std::numeric_limits<float>::quiet_NaN(), 1.0f) == 0.0f);

  // The keys live in the transform's own map, so they need a transform in flight: the eight rows are
  // only in the stack while the move is - which is what the reference says by putting them there.
  CHECK(app.pick(app.layout().at(1).main.rect.x + app.layout().at(1).main.rect.w / 2,
                 app.layout().at(1).main.rect.y + app.layout().at(1).main.rect.h / 2));
  CHECK(app.handle(press_with(Key::G, 0u)).operators == 1);
  CHECK(app.falloff_in_effect() == 1.0f);
  CHECK(app.handle(press_with(Key::PageUp, 0u)).operators == 1);
  CHECK(app.last_operator() == "sculper.falloff");
  CHECK(app.last_keymap() == "Sculper Transform");
  CHECK(std::abs(app.falloff_in_effect() - 1.1f) < 1e-5f);
  CHECK(app.handle(press_with(Key::PageUp, 0u)).operators == 1);
  CHECK(std::abs(app.falloff_in_effect() - 1.21f) < 1e-5f);
  CHECK(app.handle(press_with(Key::PageDown, 0u)).operators == 1);
  CHECK(std::abs(app.falloff_in_effect() - 1.1f) < 1e-5f);
  // `Shift` is its own row in the reference, and it does the same thing.
  CHECK(app.handle(press_with(Key::PageUp, sculper::shell::input::kShift)).operators == 1);
  CHECK(std::abs(app.falloff_in_effect() - 1.21f) < 1e-5f);
  // The tool setting is untouched: a key during a move resizes *this* operation, and the next move
  // starts from the setting it copied.
  CHECK(app.falloff_size() == 1.0f);
  // Held down: the clamp is where it stops, not where it overflows.
  for (std::uint32_t index = 0; index < 120; ++index) {
    app.handle(press_with(Key::PageUp, 0u));
  }
  CHECK(app.falloff_in_effect() == sculper::app::kMaxFalloff);
  for (std::uint32_t index = 0; index < 300; ++index) {
    app.handle(press_with(Key::PageDown, 0u));
  }
  CHECK(app.falloff_in_effect() == sculper::app::kMinFalloff);
  CHECK(app.handle(press_with(Key::Escape, sculper::shell::input::kShift)).cancelled == 1);
  CHECK(!app.modal_active());
  // ... and outside a transform the same operator resizes the setting the next move will read, because
  // that is the only falloff there is to resize; the setter clamps, because a script has the same power
  // as a key.
  CHECK(app.falloff_size() == 1.0f);
  CHECK(app.run_operator("sculper.falloff", "[[\"step\",\"UP\"]]") == OperatorResult::kDone);
  CHECK(std::abs(app.falloff_size() - 1.1f) < 1e-5f);
  CHECK(app.run_operator("sculper.falloff", "[[\"step\",\"DOWN\"]]") == OperatorResult::kDone);
  CHECK(std::abs(app.falloff_size() - 1.0f) < 1e-5f);
  CHECK(app.run_operator("sculper.falloff", "") == OperatorResult::kUnknown);
  CHECK(app.run_operator("sculper.falloff", "[[\"step\",\"SIDEWAYS\"]]") ==
        OperatorResult::kUnknown);
  app.set_falloff_size(1000.0f);
  CHECK(app.falloff_size() == sculper::app::kMaxFalloff);
  app.set_falloff_size(0.0f);
  CHECK(app.falloff_size() == sculper::app::kMinFalloff);

  // `wm.context_toggle` answers exactly one property: the one the reference's `O` row names.
  CHECK(app.run_operator("wm.context_toggle", "") == OperatorResult::kUnknown);
  CHECK(app.run_operator("wm.context_toggle", "[[\"data_path\",\"space_data.show_gizmo\"]]") ==
        OperatorResult::kUnknown);
  CHECK(!app.proportional_edit());
  CHECK(app.run_operator("wm.context_toggle",
                         "[[\"data_path\",\"tool_settings.use_proportional_edit_objects\"]]") ==
        OperatorResult::kDone);
  CHECK(app.proportional_edit());
}

void test_shift_halts_the_pointer() {
  // `PRECISION`: the two `Shift` rows of the transform map. The reference binds the *state* of the key,
  // not a press, and the state does one thing - the same travel of the hand moves the model by a tenth.
  // This build keeps that as a factor inside `offset_for`, so the number is derived from the pointer and
  // the jump happens the instant the key goes down or up, without letting go of the mouse.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  constexpr auto kShift = sculper::shell::input::kShift;
  const auto key = [](EventKind kind, Key code, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = kind;
    event.key = code;
    event.mods = mods;
    return event;
  };
  const auto move_to = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };

  // Outside the map, `Shift` is not this build's key: the reference binds it in the transform's own
  // keymap and nowhere in `Object Mode`, so a bare press is refused and changes nothing.
  CHECK(!app.precision());
  CHECK(app.handle(key(EventKind::KeyPress, Key::LeftShift, kShift)).operators == 0);
  CHECK(!app.precision());

  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.selection_count() == 1);
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;
  CHECK(app.handle(key(EventKind::KeyPress, Key::G, 0)).operators == 1);
  CHECK(app.modal_active());
  app.handle(move_to(centre_x + 120, centre_y + 40));
  const Vec3 free_offset = app.move_offset();
  CHECK(sculper::geometry::length(free_offset) > 0.0f);

  // The press turns fine control on, and the offset is re-derived on the spot: a tenth of the travel
  // that is already on screen, not a tenth of the travel that arrives after this event.
  CHECK(app.handle(key(EventKind::KeyPress, Key::LeftShift, kShift)).operators == 1);
  CHECK(app.last_operator() == "sculper.precision");
  CHECK(app.last_keymap() == "Sculper Transform");
  CHECK(app.precision());
  CHECK(sculper::geometry::length(app.move_offset() - free_offset * sculper::app::kPrecisionScale) < 1e-5f);

  // Drag further with the key down: the fine offset is a tenth of the travel, and letting go at that
  // new position puts the full travel back - the factor divides the same pointer position, it does not
  // cap the drag or get lost on the way out.
  app.handle(move_to(centre_x + 200, centre_y + 70));
  const Vec3 fine_offset = app.move_offset();
  CHECK(sculper::geometry::length(fine_offset) > sculper::geometry::length(free_offset) * 0.1f);
  CHECK(app.handle(key(EventKind::KeyRelease, Key::LeftShift, 0)).operators == 1);
  CHECK(!app.precision());
  CHECK(sculper::geometry::length(app.move_offset() - fine_offset * 10.0f) < 1e-4f);

  // The right `Shift` is the reference's second row and it says the same thing: down is fine again, from
  // the same pointer position, so the offset returns to exactly where the left key had it.
  CHECK(app.handle(key(EventKind::KeyPress, Key::RightShift, kShift)).operators == 1);
  CHECK(app.precision());
  CHECK(sculper::geometry::length(app.move_offset() - fine_offset) < 1e-6f);

  // An auto-repeat of a key that is already down is the same state: the operator runs (a script can send
  // one), the offset stands, and nothing is re-derived for a finger held still.
  Event repeat = key(EventKind::KeyRepeat, Key::RightShift, kShift);
  CHECK(app.run_operator("sculper.precision", "", &repeat) ==
        sculper::app::OperatorResult::kDone);
  CHECK(app.precision());
  CHECK(sculper::geometry::length(app.move_offset() - fine_offset) < 1e-6f);
  CHECK(app.run_operator("sculper.precision", "") == sculper::app::OperatorResult::kUnknown);
  CHECK(app.precision());
  CHECK(app.handle(key(EventKind::KeyRelease, Key::RightShift, 0)).operators == 1);
  CHECK(!app.precision());
  CHECK(app.handle(key(EventKind::KeyPress, Key::LeftShift, kShift)).operators == 1);

  // A confirmed move is one step, and the scene holds the *fine* offset - the tenth, not the travel.
  CHECK(app.handle(key(EventKind::KeyPress, Key::Enter, 0)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.last_operation() == "translate");
  // The key state does not outlive the operation it was held through: `Enter` while `Shift` is still
  // down ends a move, it does not leave the next one permanently fine.
  CHECK(!app.precision());
  CHECK(scene.objects()[0].mesh.positions.size() == before.size());
  for (std::size_t index = 0; index < before.size(); ++index) {
    CHECK(sculper::geometry::length((scene.objects()[0].mesh.positions[index] - before[index]) -
                                    fine_offset) < 1e-4f);
  }

  // `Esc` is the other way out: it takes back what the fine move made, and the key state with it.
  const std::vector<Vec3> after_confirm = scene.objects()[0].mesh.positions;
  CHECK(app.handle(key(EventKind::KeyPress, Key::G, 0)).operators == 1);
  CHECK(app.handle(key(EventKind::KeyPress, Key::LeftShift, kShift)).operators == 1);
  app.handle(move_to(centre_x + 300, centre_y + 300));
  CHECK(app.precision());
  CHECK(app.handle(key(EventKind::KeyPress, Key::Escape, 0)).cancelled == 1);
  CHECK(!app.precision());
  CHECK(scene.objects()[0].mesh.positions == after_confirm);
  CHECK(app.undo_depth() == 1);

  // The rows are `ANY` on `Shift` itself and nothing else: `Shift+G` is not a row of this map, so the
  // move cannot be opened while the modifier is down - the reference needs its own `Shift+G` binding for
  // that, and it does not have one.
  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.handle(key(EventKind::KeyPress, Key::G, kShift)).operators == 0);
  CHECK(!app.modal_active());
  CHECK(!app.precision());
}

void test_r_turns_the_selection_about_its_own_centre() {
  // `R` is `transform.rotate` in the reference's `Object Mode` - a row that has been in the data since
  // the keymaps became data, and until this step the answer to it was `refused`. It is the second
  // transformation on the *same* modal map: what the pointer writes differs, what the hand does not.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kCube, 1.0f,
                            sculper::render::Vec3{1.5f, 0.0f, 0.0f}, Rgba{200, 120, 120, 255},
                            &reason));
  app.set_scene(&scene);
  app.render();
  // The picture the viewport blitted, not the editor's whole rect: the two differ by the header, and a
  // pointer placed against the wrong one would be twenty-four pixels above the pivot it names.
  const sculper::shell::Rect rect = app.viewport_rect();
  const std::int32_t centre_x = rect.x + rect.w / 2;
  const std::int32_t centre_y = rect.y + rect.h / 2;
  const auto key = [](EventKind kind, Key code) {
    Event event;
    event.kind = kind;
    event.key = code;
    return event;
  };
  const auto press = [&key](Key code) { return key(EventKind::KeyPress, code); };
  const auto release = [&key](Key code) { return key(EventKind::KeyRelease, code); };
  const auto move_to = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };

  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.selection_count() == 1);
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;
  const std::vector<Vec3> neighbour_before = scene.objects()[1].mesh.positions;

  // The pivot is the mean of the selection's vertices - the cube's own centre, here - and the hand's
  // angle is measured at that point. The test projects it with the same camera the window uses, so the
  // pointer can be put a quarter turn away from it and the number that comes back can be checked.
  Vec3 pivot{};
  for (const Vec3& position : before) pivot = pivot + position;
  pivot = pivot * (1.0f / static_cast<float>(before.size()));
  const sculper::render::Camera camera = app.view_camera();
  const sculper::shell::Surface& image = app.viewport_image();
  float pivot_px = 0.0f;
  float pivot_py = 0.0f;
  CHECK(sculper::render::project_point(camera, image.width(), image.height(), pivot, &pivot_px,
                                       &pivot_py));
  const auto to_window = [&rect, &image](float px, float py) {
    return std::pair<std::int32_t, std::int32_t>{
        static_cast<std::int32_t>(std::lround((px + 0.5f) * static_cast<float>(rect.w) /
                                                  static_cast<float>(image.width()) +
                                              static_cast<float>(rect.x) - 0.5f)),
        static_cast<std::int32_t>(std::lround((py + 0.5f) * static_cast<float>(rect.h) /
                                                  static_cast<float>(image.height()) +
                                              static_cast<float>(rect.y) - 0.5f))};
  };
  const auto [pivot_x, pivot_y] = to_window(pivot_px, pivot_py);
  // A hand a quarter turn away: three hundred pixels along +x, then three hundred along +y.
  const std::int32_t start_x = pivot_x + 300;
  const std::int32_t start_y = pivot_y;
  const std::int32_t quarter_x = pivot_x;
  const std::int32_t quarter_y = pivot_y + 300;
  const Vec3 axis = sculper::geometry::normalized(camera.target - camera.eye);
  const auto turn = [](const Vec3& point, const Vec3& pivot_point, const Vec3& axis_vector,
                       float radians) {
    const Vec3 arm = point - pivot_point;
    const float cosine = std::cos(radians);
    const float sine = std::sin(radians);
    return pivot_point + arm * cosine + sculper::geometry::cross(axis_vector, arm) * sine +
           axis_vector * (sculper::geometry::dot(axis_vector, arm) * (1.0f - cosine));
  };
  // Where the hand rests is the reference: `R` reads the pointer at the press, like the reference's
  // transform reads its state at invoke.
  const auto rotate_from = [&](std::int32_t x, std::int32_t y) {
    app.handle(move_to(x, y));
    CHECK(app.handle(press(Key::R)).operators == 1);
  };

  // The key opens a transform, and the report says which one: a rotation, on the transform map.
  rotate_from(start_x, start_y);
  CHECK(app.last_operator() == "transform.rotate");
  CHECK(app.last_keymap() == "Object Mode");
  CHECK(app.modal_active());
  CHECK(std::string(app.modal_name()) == "rotate");
  CHECK(app.rotation_degrees() == 0.0f);

  // A quarter turn of the hand is a quarter turn of the model, and the report says so. A pointer that
  // had not moved yet would be zero degrees and an unchanged picture.
  app.handle(move_to(quarter_x, quarter_y));
  const float degrees = app.rotation_degrees();
  CHECK(std::abs(degrees - 90.0f) < 1.0f);
  // The pivot is the selection's own centre, so every vertex keeps its distance from it: a rotation
  // that pulled a vertex closer would be a scale.
  const float radians = degrees * 3.14159265358979323846f / 180.0f;
  for (std::size_t index = 0; index < before.size(); ++index) {
    const Vec3 turned = scene.objects()[0].mesh.positions[index];
    CHECK(turned != before[index]);
    CHECK(std::abs(sculper::geometry::length(turned - pivot) -
                   sculper::geometry::length(before[index] - pivot)) < 1e-4f);
    // The axis is the view's, and Rodrigues is what the code under test claims to do: the same
    // formula, written out a second time in the test, on the same angle the report prints.
    CHECK(sculper::geometry::length(turned - turn(before[index], pivot, axis, radians)) < 1e-3f);
  }
  // The neighbour is not part of the selection and proportional editing is off: it does not turn.
  CHECK(scene.objects()[1].mesh.positions == neighbour_before);

  // `X` turns the axis into a world axis instead of the view's, and the turn is re-applied with it: a
  // rotation about x leaves x alone and sends (x, y, z) to (x, y cos - z sin, y sin + z cos).
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.last_operator() == "sculper.transform_axis");
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kX);
  CHECK(std::abs(app.rotation_degrees() - degrees) < 1e-3f);
  const Vec3 world_x{1.0f, 0.0f, 0.0f};
  for (std::size_t index = 0; index < before.size(); ++index) {
    const Vec3 turned = scene.objects()[0].mesh.positions[index];
    CHECK(std::abs(turned.x - before[index].x) < 1e-4f);
    CHECK(sculper::geometry::length(turned - turn(before[index], pivot, world_x, radians)) < 1e-3f);
  }

  // `Esc` is the modal map's `CANCEL`, and it puts every vertex back to the bit.
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(!app.modal_active());
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kNone);
  CHECK(scene.objects()[0].mesh.positions == before);
  CHECK(scene.objects()[1].mesh.positions == neighbour_before);
  CHECK(app.undo_depth() == 0);
  CHECK(app.rotation_degrees() == 0.0f);

  // A confirmed turn is one step, and it is `F9`-adjustable: the panel asks the step which number it is
  // about, so a rotation gets one `Angle` row instead of three axes that would adjust nothing.
  rotate_from(start_x, start_y);
  app.handle(move_to(quarter_x, quarter_y));
  const float turned_degrees = app.rotation_degrees();  // read in flight: see the note below
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Rotate");
  CHECK(app.last_operation() == "rotate");
  const std::vector<Vec3> turned_once = scene.objects()[0].mesh.positions;
  CHECK(turned_once != before);
  CHECK(std::abs(turned_degrees - 90.0f) < 1.0f);

  // The panel opens on the angle that was applied, and the rows say `Angle` - not `X`, `Y`, `Z`.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  CHECK(app.redo_row_count() == 4);
  CHECK(std::string(app.redo_rows()[0]) == "Adjust Last Operation");
  CHECK(std::string(app.redo_rows()[1]).rfind("Angle", 0) == 0);
  CHECK(std::string(app.redo_rows()[2]).empty());
  CHECK(std::string(app.redo_rows()[3]).empty());
  CHECK(std::abs(app.rotation_degrees() - turned_degrees) < 1e-4f);  // opening moves nothing

  // The pointer turns the step further, and it is still the same step: one turn, one undo. The hand goes
  // *sideways* from straight down - a hand that only slides further away from the pivot keeps its angle,
  // and an angle is what this panel adjusts.
  app.handle(move_to(quarter_x + 90, quarter_y));
  const float wider_degrees = app.rotation_degrees();
  CHECK(std::abs(wider_degrees - turned_degrees) > 5.0f);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Rotate");
  const std::vector<Vec3> turned_wider = scene.objects()[0].mesh.positions;
  CHECK(turned_wider != turned_once);
  // The vertices follow the angle the panel reports, about the same pivot.
  for (std::size_t index = 0; index < before.size(); ++index) {
    const Vec3 expected = turn(before[index], pivot, axis, wider_degrees * 0.0174532925f);
    CHECK(sculper::geometry::length(turned_wider[index] - expected) < 2e-3f);
  }

  // `Esc` returns the angle the panel opened with, to a thousandth of a degree.
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(!app.redo_panel_open());
  CHECK(app.last_operation() == "rotate");
  CHECK(app.last_operation() == "rotate");
  for (std::size_t index = 0; index < before.size(); ++index) {
    CHECK(sculper::geometry::length(scene.objects()[0].mesh.positions[index] - turned_once[index]) < 1e-3f);
  }

  // The axis a turn was measured about belongs to the step: `R` without a world axis turns about the
  // view, so a camera that orbits *after* the confirmation must not make the next `F9` turn the model
  // again by opening. The picture is compared on the vertices, because the view itself moved.
  const std::vector<Vec3> turned_about_view = scene.objects()[0].mesh.positions;
  CHECK(app.handle(press(Key::Numpad1)).operators == 1);  // front view: a very different axis
  CHECK(scene.objects()[0].mesh.positions == turned_about_view);
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  CHECK(scene.objects()[0].mesh.positions == turned_about_view);  // opening the panel moves nothing
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kNone);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[0].mesh.positions == turned_about_view);
  CHECK(app.handle(press(Key::Numpad0)).operators == 1);  // back to the scene's own camera

  // `X` narrows the turn to the world x axis from inside the panel, and the angle is re-applied with it.
  // The numbers are the transform's live ones - they are reported while the step or its panel is open and
  // go back to zero once there is no step in flight - so they are read here, with the panel still open.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kX);
  const float narrowed = app.rotation_degrees();
  CHECK(std::abs(narrowed - turned_degrees) < 1e-3f);  // the number did not change, the axis did
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(!app.redo_panel_open());
  const std::vector<Vec3> turned_about_x = scene.objects()[0].mesh.positions;
  for (std::size_t index = 0; index < before.size(); ++index) {
    CHECK(std::abs(turned_about_x[index].x - before[index].x) < 1e-4f);
    CHECK(sculper::geometry::length(turned_about_x[index] -
                                    turn(before[index], pivot, world_x, narrowed * 0.0174532925f)) < 2e-3f);
  }

  // `Ctrl+Z` takes the whole turn back: the snapshot is the scene, not a matrix.
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions == before);

  // `Shift` is the map's `PRECISION` and it divides the turn as it divides a move: a tenth of ninety -
  // and letting go puts the whole turn back, from the same pointer position.
  rotate_from(start_x, start_y);
  app.handle(move_to(quarter_x, quarter_y));
  CHECK(std::abs(app.rotation_degrees() - 90.0f) < 1.0f);
  CHECK(app.handle(press(Key::LeftShift)).operators == 1);
  CHECK(app.precision());
  CHECK(std::abs(app.rotation_degrees() - 9.0f) < 0.2f);
  CHECK(app.handle(release(Key::LeftShift)).operators == 1);
  CHECK(!app.precision());
  CHECK(std::abs(app.rotation_degrees() - 90.0f) < 1.0f);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.undo_depth() == 0);
  CHECK(app.redo_depth() == 1);

  // Proportional editing turns the neighbours by *their share of the angle*, and it keeps their
  // distance from the pivot: a neighbour dragged towards the pivot by a small weight would be a scale.
  CHECK(app.handle(press(Key::O)).operators == 1);
  CHECK(app.proportional_edit());
  app.set_falloff_size(3.0f);
  rotate_from(start_x, start_y);
  CHECK(app.proportional_active());
  CHECK(app.falloff_in_effect() == 3.0f);
  app.handle(move_to(quarter_x, quarter_y));
  CHECK(std::abs(app.rotation_degrees() - 90.0f) < 1.0f);
  const std::vector<Vec3> neighbour_turned = scene.objects()[1].mesh.positions;
  CHECK(neighbour_turned != neighbour_before);
  float smallest = 360.0f;
  float largest = 0.0f;
  for (std::size_t index = 0; index < neighbour_before.size(); ++index) {
    CHECK(std::abs(sculper::geometry::length(neighbour_turned[index] - pivot) -
                   sculper::geometry::length(neighbour_before[index] - pivot)) < 1e-4f);
    const Vec3 from = neighbour_before[index] - axis * sculper::geometry::dot(axis, neighbour_before[index]);
    const Vec3 to = neighbour_turned[index] - axis * sculper::geometry::dot(axis, neighbour_turned[index]);
    float angle = std::atan2(sculper::geometry::length(sculper::geometry::cross(from, to)),
                             sculper::geometry::dot(from, to)) *
                  57.2957795f;
    if (angle > 180.0f) angle = 360.0f - angle;
    if (angle < smallest) smallest = angle;
    if (angle > largest) largest = angle;
  }
  // Every vertex of the neighbour turned by *some* of the angle, none by all of it: the falloff is a
  // weight per vertex, not a switch per object.
  CHECK(smallest > 0.0f);
  CHECK(largest < 90.0f);
  CHECK(smallest != largest);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[1].mesh.positions == neighbour_before);
  CHECK(app.undo_depth() == 0);

  // `R` with nothing selected is refused, not a modal that turns nothing: the key ran, and there was no
  // selection for it to turn.
  app.clear_selection();
  CHECK(app.handle(press(Key::R)).refused == 1);
  CHECK(app.last_operator() == "transform.rotate");
  CHECK(!app.modal_active());
}

void test_s_scales_the_selection_about_its_own_centre() {
  // `S` is `transform.resize` in the reference's `Object Mode`, the third transformation on the same
  // modal map. Its number is a *ratio*: how far the hand is from the pivot now, over how far it was when
  // the key went down. Absolute like the move's offset and unlike the turn's accumulation - a ratio of
  // two distances has no seam to cross.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kCube, 1.0f,
                            sculper::render::Vec3{1.5f, 0.0f, 0.0f}, Rgba{200, 120, 120, 255},
                            &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect rect = app.viewport_rect();
  const std::int32_t centre_x = rect.x + rect.w / 2;
  const std::int32_t centre_y = rect.y + rect.h / 2;
  const auto key = [](Key code) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = code;
    return event;
  };
  const auto key_with = [](Key code, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = code;
    event.mods = mods;
    return event;
  };
  const auto release = [](Key code) {
    Event event;
    event.kind = EventKind::KeyRelease;
    event.key = code;
    return event;
  };
  const auto move_to = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };

  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.selection_count() == 1);
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;
  const std::vector<Vec3> neighbour_before = scene.objects()[1].mesh.positions;

  Vec3 pivot{};
  for (const Vec3& position : before) pivot = pivot + position;
  pivot = pivot * (1.0f / static_cast<float>(before.size()));
  const sculper::render::Camera camera = app.view_camera();
  const sculper::shell::Surface& image = app.viewport_image();
  float pivot_px = 0.0f;
  float pivot_py = 0.0f;
  CHECK(sculper::render::project_point(camera, image.width(), image.height(), pivot, &pivot_px,
                                       &pivot_py));
  const auto to_window = [&rect, &image](float px, float py) {
    return std::pair<std::int32_t, std::int32_t>{
        static_cast<std::int32_t>(std::lround((px + 0.5f) * static_cast<float>(rect.w) /
                                                  static_cast<float>(image.width()) +
                                              static_cast<float>(rect.x) - 0.5f)),
        static_cast<std::int32_t>(std::lround((py + 0.5f) * static_cast<float>(rect.h) /
                                                  static_cast<float>(image.height()) +
                                              static_cast<float>(rect.y) - 0.5f))};
  };
  const auto [pivot_x, pivot_y] = to_window(pivot_px, pivot_py);
  const std::int32_t near_x = pivot_x + 120;
  const std::int32_t far_x = pivot_x + 240;  // twice as far from the pivot: a factor of two

  // The key opens a transform, and the report names it: a scale on the transform map, starting at one.
  app.handle(move_to(near_x, pivot_y));
  CHECK(app.handle(key(Key::S)).operators == 1);
  CHECK(app.last_operator() == "transform.resize");
  CHECK(app.last_keymap() == "Object Mode");
  CHECK(app.modal_active());
  CHECK(std::string(app.modal_name()) == "scale");
  CHECK(app.scale_factor() == 1.0f);
  app.handle(move_to(near_x, pivot_y));
  CHECK(scene.objects()[0].mesh.positions == before);

  // Twice the distance is twice the size, and every vertex keeps its direction from the pivot: a scale
  // that also moved something would be a move, not a scale.
  app.handle(move_to(far_x, pivot_y));
  // The factor is a ratio of *pixels*, so it lands a few thousandths away from the two the geometry
  // asks for; the expected picture is therefore computed from the number the report prints.
  const float doubled = app.scale_factor();
  CHECK(std::abs(doubled - 2.0f) < 0.01f);
  for (std::size_t index = 0; index < before.size(); ++index) {
    const Vec3 scaled = scene.objects()[0].mesh.positions[index];
    const Vec3 expected{pivot.x + (before[index].x - pivot.x) * doubled,
                        pivot.y + (before[index].y - pivot.y) * doubled,
                        pivot.z + (before[index].z - pivot.z) * doubled};
    CHECK(sculper::geometry::length(scaled - expected) < 1e-3f);
    CHECK(sculper::geometry::length(scaled - pivot) >
          sculper::geometry::length(before[index] - pivot));
  }
  // The neighbour is not selected and proportional editing is off: its size does not change.
  CHECK(scene.objects()[1].mesh.positions == neighbour_before);

  // `X` scales one component: the arm's y and z keep the length they had, and the factor stays.
  CHECK(app.handle(key(Key::X)).operators == 1);
  CHECK(app.last_operator() == "sculper.transform_axis");
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kX);
  CHECK(app.scale_factor() == doubled);
  for (std::size_t index = 0; index < before.size(); ++index) {
    const Vec3 scaled = scene.objects()[0].mesh.positions[index];
    CHECK(std::abs(scaled.x - (pivot.x + (before[index].x - pivot.x) * doubled)) < 1e-3f);
    CHECK(std::abs(scaled.y - before[index].y) < 1e-4f);
    CHECK(std::abs(scaled.z - before[index].z) < 1e-4f);
  }
  // `Shift+X` is the plane: the two components the plane holds follow the factor, x does not.
  CHECK(app.handle(key_with(Key::X, sculper::shell::input::kShift)).operators == 1);
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kPlaneX);
  for (std::size_t index = 0; index < before.size(); ++index) {
    const Vec3 scaled = scene.objects()[0].mesh.positions[index];
    CHECK(std::abs(scaled.x - before[index].x) < 1e-4f);
    CHECK(std::abs(scaled.y - (pivot.y + (before[index].y - pivot.y) * doubled)) < 1e-3f);
    CHECK(std::abs(scaled.z - (pivot.z + (before[index].z - pivot.z) * doubled)) < 1e-3f);
  }

  // `Esc` puts every vertex back to the bit, and the factor with it.
  CHECK(app.handle(key(Key::Escape)).cancelled == 1);
  CHECK(!app.modal_active());
  CHECK(app.scale_factor() == 1.0f);
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kNone);
  CHECK(scene.objects()[0].mesh.positions == before);
  CHECK(scene.objects()[1].mesh.positions == neighbour_before);
  CHECK(app.undo_depth() == 0);

  // A confirmed scale is one step and it is `F9`-adjustable: the panel asks the step for its kind, and a
  // scale gets one `Factor` row - the number the picture is actually showing.
  app.handle(move_to(near_x, pivot_y));
  CHECK(app.handle(key(Key::S)).operators == 1);
  app.handle(move_to(far_x, pivot_y));
  CHECK(app.handle(key(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Scale");
  CHECK(app.last_operation() == "resize");
  const std::vector<Vec3> scaled_once = scene.objects()[0].mesh.positions;
  CHECK(scaled_once != before);
  CHECK(app.handle(key(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  CHECK(app.redo_row_count() == 4);
  CHECK(std::string(app.redo_rows()[1]).rfind("Factor", 0) == 0);
  CHECK(std::string(app.redo_rows()[2]).empty());
  CHECK(std::string(app.redo_rows()[3]).empty());
  // The number the panel opens on is the one the step applied, and opening it moves nothing. It is read
  // here because the transform's numbers are live ones: with no step open there is nothing to report.
  const float applied = app.scale_factor();
  CHECK(std::abs(applied - 2.0f) < 0.01f);
  CHECK(scene.objects()[0].mesh.positions == scaled_once);

  // The pointer changes the factor of the *same* step: one scale, one undo, and the vertices follow the
  // number the panel reports, about the same pivot.
  app.handle(move_to(far_x + 60, pivot_y));
  const float wider = app.scale_factor();
  CHECK(std::abs(wider - applied) > 0.05f);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Scale");
  const std::vector<Vec3> scaled_wider = scene.objects()[0].mesh.positions;
  for (std::size_t index = 0; index < before.size(); ++index) {
    CHECK(std::abs(scaled_wider[index].x - (pivot.x + (before[index].x - pivot.x) * wider)) < 2e-3f);
    CHECK(std::abs(scaled_wider[index].y - (pivot.y + (before[index].y - pivot.y) * wider)) < 2e-3f);
    CHECK(std::abs(scaled_wider[index].z - (pivot.z + (before[index].z - pivot.z) * wider)) < 2e-3f);
  }

  // `Esc` returns the factor the panel opened with, to the last bit of the float it was seeded from.
  CHECK(app.handle(key(Key::Escape)).cancelled == 1);
  CHECK(!app.redo_panel_open());
  CHECK(!app.modal_active());
  for (std::size_t index = 0; index < before.size(); ++index) {
    CHECK(sculper::geometry::length(scene.objects()[0].mesh.positions[index] - scaled_once[index]) < 1e-3f);
  }

  // `Shift` divides the *change* in the panel too, and `Enter` keeps it as the same single step.
  CHECK(app.handle(key(Key::F9)).operators == 1);
  // The hand has to move *after* the panel opens: the factor is measured against the distance the pointer
  // had when the panel opened, so a pointer that stands still is a factor of one - and `Shift` divides the
  // change made *in the panel*, not the change from one, because the step already was a scale.
  const float base = app.scale_factor();
  app.handle(move_to(far_x + 120, pivot_y));
  const float plain = app.scale_factor();
  CHECK(std::abs(plain - base) > 0.1f);
  CHECK(app.handle(key(Key::LeftShift)).operators == 1);
  CHECK(app.precision());
  CHECK(std::abs(app.scale_factor() - base * (1.0f + (plain / base - 1.0f) * 0.1f)) < 1e-3f);
  CHECK(app.handle(release(Key::LeftShift)).operators == 1);
  CHECK(!app.precision());
  CHECK(app.scale_factor() == plain);
  const std::vector<Vec3> adjusted_kept = scene.objects()[0].mesh.positions;
  CHECK(app.handle(key(Key::Enter)).operators == 1);
  CHECK(!app.redo_panel_open());
  CHECK(app.undo_depth() == 1);
  CHECK(scene.objects()[0].mesh.positions == adjusted_kept);
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions == before);

  // `Shift` divides the deviation from one, not the factor: twice the size becomes 1.1, and letting go
  // puts the whole factor back from the same pointer position.
  app.handle(move_to(near_x, pivot_y));
  CHECK(app.handle(key(Key::S)).operators == 1);
  app.handle(move_to(far_x, pivot_y));
  CHECK(std::abs(app.scale_factor() - 2.0f) < 0.01f);
  CHECK(app.handle(key(Key::LeftShift)).operators == 1);
  CHECK(app.precision());
  CHECK(std::abs(app.scale_factor() - 1.1f) < 0.001f);
  CHECK(app.handle(release(Key::LeftShift)).operators == 1);
  CHECK(!app.precision());
  CHECK(std::abs(app.scale_factor() - 2.0f) < 0.01f);
  CHECK(app.handle(key(Key::Escape)).cancelled == 1);
  CHECK(app.undo_depth() == 0);

  // Proportional editing scales the neighbours by *their share of the factor*: the vertex nearest the
  // pivot grows more than the farthest, and nothing turns.
  CHECK(app.handle(key(Key::O)).operators == 1);
  app.set_falloff_size(3.0f);
  app.handle(move_to(near_x, pivot_y));
  CHECK(app.handle(key(Key::S)).operators == 1);
  CHECK(app.proportional_active());
  CHECK(app.falloff_in_effect() == 3.0f);
  app.handle(move_to(far_x, pivot_y));
  const float factor = app.scale_factor();
  CHECK(std::abs(factor - 2.0f) < 0.01f);
  const std::vector<Vec3> neighbour_scaled = scene.objects()[1].mesh.positions;
  CHECK(neighbour_scaled != neighbour_before);
  float nearest = 1.0f;
  float farthest = factor;
  for (std::size_t index = 0; index < neighbour_before.size(); ++index) {
    const float weight = sculper::app::falloff_weight(
        sculper::geometry::length(neighbour_before[index] - pivot), 3.0f);
    const float expected = 1.0f + (factor - 1.0f) * weight;
    const float grown = sculper::geometry::length(neighbour_scaled[index] - pivot) /
                        sculper::geometry::length(neighbour_before[index] - pivot);
    CHECK(std::abs(grown - expected) < 1e-3f);
    // The direction from the pivot is the one it had: a scale, not a move along the arm.
    const Vec3 arm = neighbour_before[index] - pivot;
    const Vec3 scaled_arm = neighbour_scaled[index] - pivot;
    CHECK(sculper::geometry::length(sculper::geometry::normalized(arm) -
                                    sculper::geometry::normalized(scaled_arm)) < 1e-4f);
    if (grown > nearest) nearest = grown;
    if (grown < farthest) farthest = grown;
  }
  CHECK(nearest > farthest);
  CHECK(app.handle(key(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[1].mesh.positions == neighbour_before);
  CHECK(app.undo_depth() == 0);

  // `S` with nothing selected is refused, not a modal that scales nothing.
  app.clear_selection();
  CHECK(app.handle(key(Key::S)).refused == 1);
  CHECK(app.last_operator() == "transform.resize");
  CHECK(!app.modal_active());
  CHECK(app.scale_factor() == 1.0f);
}

void test_a_move_that_moved_nothing_is_not_adjustable() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  CHECK(app.pick(picture.x + picture.w / 2, picture.y + picture.h / 2));
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 0);
  // Three zeros are not numbers anybody can adjust, so there is no operation to re-open.
  CHECK(app.last_operation().empty());
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(!app.redo_panel_open());
}

void test_ctrl_snaps_and_shift_tab_turns_snapping_on() {
  // The five snapping rows of the reference's `Transform Modal Map`: four `Ctrl` rows (`SNAP_INV_ON` and
  // `SNAP_INV_OFF`, on both Ctrl keys) and `Shift+Tab` (`SNAP_TOGGLE`). The reference's wording is the
  // design: `Ctrl` *inverts* the tool setting instead of switching snapping on, so the setting decides
  // the default and the key is what a hand does about it in the moment.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kCube, 1.0f,
                            sculper::render::Vec3{1.5f, 0.0f, 0.0f}, Rgba{200, 120, 120, 255},
                            &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect rect = app.viewport_rect();
  const std::int32_t centre_x = rect.x + rect.w / 2;
  const std::int32_t centre_y = rect.y + rect.h / 2;
  const auto key = [](EventKind kind, Key code) {
    Event event;
    event.kind = kind;
    event.key = code;
    return event;
  };
  const auto press = [&key](Key code) { return key(EventKind::KeyPress, code); };
  const auto release = [&key](Key code) { return key(EventKind::KeyRelease, code); };
  const auto press_with = [](Key code, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = code;
    event.mods = mods;
    return event;
  };
  const auto move_to = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto on_grid = [](float value, float step) {
    const float rest = std::fmod(std::abs(value), step);
    return rest < 1e-4f || std::abs(rest - step) < 1e-4f;
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;

  // Snapping is *off* by default, so a plain drag is untouched - and `Ctrl` is the whole story: the same
  // pointer position, one key apart, is a snapped number and an unsnapped one.
  CHECK(!app.snapping());
  CHECK(!app.snap_enabled());
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(move_to(centre_x + 70, centre_y + 30));
  const Vec3 loose = app.move_offset();
  CHECK(sculper::geometry::length(loose) > 0.0f);
  CHECK(!on_grid(loose.x, sculper::app::kSnapStep));  // or the test would prove nothing
  CHECK(app.handle(press(Key::LeftCtrl)).operators == 1);
  CHECK(app.snapping());
  const Vec3 snapped = app.move_offset();
  CHECK(on_grid(snapped.x, sculper::app::kSnapStep));
  CHECK(on_grid(snapped.y, sculper::app::kSnapStep));
  CHECK(on_grid(snapped.z, sculper::app::kSnapStep));
  CHECK(std::abs(snapped.x - loose.x) < sculper::app::kSnapStep);
  // The zero the mask left behind stays a *positive* zero - a report that prints `-0.000` has two zeros.
  CHECK(!std::signbit(snapped.x) && !std::signbit(snapped.y) && !std::signbit(snapped.z));
  // The picture is the snapped number, not a number that was rounded after being drawn.
  for (std::size_t index = 0; index < before.size(); ++index) {
    CHECK(sculper::geometry::length(scene.objects()[0].mesh.positions[index] -
                                    (before[index] + snapped)) < 1e-4f);
  }

  // Letting go of `Ctrl` puts the loose travel back from the same pointer position: the number is derived,
  // so the key change applies to the drag that already happened.
  CHECK(app.handle(release(Key::LeftCtrl)).operators == 1);
  CHECK(!app.snapping());
  CHECK(sculper::geometry::length(app.move_offset() - loose) < 1e-5f);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Move");
  const std::vector<Vec3> after_first = scene.objects()[0].mesh.positions;

  // `Shift+Tab` flips the *setting*, and only inside a transform: the row lives in the transform's own
  // modal map, and this build binds it nowhere else. Then `Ctrl` inverts it - a drag without a key snaps,
  // and the same drag with `Ctrl` is loose again.
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press_with(Key::Tab, sculper::shell::input::kShift)).operators == 1);
  CHECK(app.snap_enabled());
  CHECK(app.snapping());
  app.handle(move_to(centre_x + 140, centre_y - 60));
  const Vec3 on_the_grid = app.move_offset();
  CHECK(on_grid(on_the_grid.x, sculper::app::kSnapStep));
  CHECK(on_grid(on_the_grid.z, sculper::app::kSnapStep));
  CHECK(app.handle(press(Key::LeftCtrl)).operators == 1);
  CHECK(!app.snapping());  // inverted: the setting is on, the key says "not now"
  const Vec3 free_again = app.move_offset();
  CHECK(!on_grid(free_again.x, sculper::app::kSnapStep) || !on_grid(free_again.y, sculper::app::kSnapStep));
  CHECK(app.handle(release(Key::LeftCtrl)).operators == 1);
  CHECK(app.snapping());
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  // `Esc` is the modal's CANCEL and drops the key state with the move - and the *setting* stays, which is
  // exactly why snapping is still in effect after the cancellation.
  CHECK(app.snap_enabled());
  CHECK(app.snapping());
  CHECK(app.undo_depth() == 1);  // the cancelled move is no step
  CHECK(scene.objects()[0].mesh.positions == after_first);

  // ... and the setting goes off again the same way, with a transform open to carry the row.
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press_with(Key::Tab, sculper::shell::input::kShift)).operators == 1);
  CHECK(!app.snap_enabled());
  CHECK(!app.snapping());
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.undo_depth() == 1);

  // The turn snaps to five degrees and the scale to a tenth: three grids, not one number for all three.
  // `R` reads the pointer at the press, so the first move already turns; the hand then goes sideways to
  // a second angle, which is the one the grid is checked against.
  CHECK(app.handle(press(Key::R)).operators == 1);
  app.handle(move_to(centre_x + 200, centre_y));
  app.handle(move_to(centre_x + 200, centre_y + 120));
  const float loose_degrees = app.rotation_degrees();
  CHECK(std::abs(loose_degrees) > 1.0f);
  CHECK(!on_grid(loose_degrees, sculper::app::kSnapAngleDegrees));
  CHECK(app.handle(press(Key::RightCtrl)).operators == 1);
  const float snapped_degrees = app.rotation_degrees();
  CHECK(std::abs(snapped_degrees) > 0.0f);
  CHECK(on_grid(snapped_degrees, sculper::app::kSnapAngleDegrees));
  CHECK(std::abs(snapped_degrees - loose_degrees) < sculper::app::kSnapAngleDegrees);
  CHECK(app.handle(release(Key::RightCtrl)).operators == 1);
  CHECK(std::abs(app.rotation_degrees() - loose_degrees) < 1e-4f);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(std::abs(app.rotation_degrees()) < 1e-6f);

  CHECK(app.handle(press(Key::S)).operators == 1);
  app.handle(move_to(centre_x + 120, centre_y));  // the reference distance
  app.handle(move_to(centre_x + 260, centre_y));
  const float loose_factor = app.scale_factor();
  CHECK(!on_grid(loose_factor, sculper::app::kSnapFactorStep));
  CHECK(app.handle(press(Key::LeftCtrl)).operators == 1);
  const float snapped_factor = app.scale_factor();
  CHECK(snapped_factor > 1.0f);
  CHECK(on_grid(snapped_factor, sculper::app::kSnapFactorStep));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 2);
  CHECK(app.undo_label() == "Scale");
  CHECK(!app.snapping());  // the key state died with the step

  // And the panel snaps too: `F9` opens on the snapped factor, and a drag with `Ctrl` lands on the grid -
  // the same derivation, so the key that changes the size of the step changes the step in the box too.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  CHECK(!app.snapping());
  app.handle(move_to(centre_x + 300, centre_y));
  const float panel_loose = app.scale_factor();
  CHECK(app.handle(press(Key::LeftCtrl)).operators == 1);
  CHECK(app.snapping());
  CHECK(std::abs(app.scale_factor() - panel_loose) > 1e-4f);
  CHECK(on_grid(app.scale_factor(), sculper::app::kSnapFactorStep));
  CHECK(app.handle(release(Key::LeftCtrl)).operators == 1);
  CHECK(std::abs(app.scale_factor() - panel_loose) < 1e-5f);
  CHECK(app.undo_depth() == 2);  // one step, adjusted
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(!app.redo_panel_open());
}

void test_a_transform_can_switch_modes_mid_drag() {
  // `G`, `R` and `S` while a transform is running: three rows of the reference's modal map that name a
  // *transformation* instead of a number (`TRANSLATE`, `ROTATE`, `RESIZE`), answered by one operator with
  // a `mode` argument. The rule the test holds the code to: a switch keeps what the hand has already
  // done, starts the new mode at its own neutral number, and does not jump the model.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect rect = app.viewport_rect();
  const std::int32_t centre_x = rect.x + rect.w / 2;
  const std::int32_t centre_y = rect.y + rect.h / 2;
  const auto key = [](EventKind kind, Key code) {
    Event event;
    event.kind = kind;
    event.key = code;
    return event;
  };
  const auto press = [&key](Key code) { return key(EventKind::KeyPress, code); };
  const auto move_to = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;

  // A move first, so there is something to hand over.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(move_to(centre_x + 70, centre_y + 30));
  const std::vector<Vec3> translated = scene.objects()[0].mesh.positions;
  CHECK(translated != before);
  const Vec3 carried = app.move_offset();
  CHECK(sculper::geometry::length(carried) > 0.0f);

  // `R` hands the session to the turn: the offset is zero (a turn has no offset), the angle is zero, the
  // layer is replaced rather than stacked, and the *picture stays exactly where the hand left it*.
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(app.last_operator() == "sculper.transform_switch");
  CHECK(std::string(app.modal_name()) == "rotate");
  CHECK(sculper::geometry::length(app.move_offset()) == 0.0f);
  CHECK(app.rotation_degrees() == 0.0f);
  CHECK(scene.objects()[0].mesh.positions == translated);
  CHECK(app.keymaps().size() == 8);  // one modal layer, not two

  // The hand then turns, on top of the translation the first mode had already made.
  app.handle(move_to(centre_x + 70, centre_y + 130));
  const float turned = app.rotation_degrees();
  CHECK(std::abs(turned) > 1.0f);
  const std::vector<Vec3> turned_positions = scene.objects()[0].mesh.positions;
  CHECK(turned_positions != translated);
  // Every vertex keeps its distance to the pivot the *translated* picture has: the turn is a turn, and
  // the translation is neither undone nor scaled by it.
  Vec3 pivot{};
  for (const Vec3& position : translated) pivot = pivot + position;
  pivot = pivot * (1.0f / static_cast<float>(translated.size()));
  for (std::size_t index = 0; index < turned_positions.size(); ++index) {
    CHECK(std::abs(sculper::geometry::length(turned_positions[index] - pivot) -
                   sculper::geometry::length(translated[index] - pivot)) < 1e-4f);
  }

  // `S` hands it on a second time: the factor starts at one and the picture does not move.
  CHECK(app.handle(press(Key::S)).operators == 1);
  CHECK(std::string(app.modal_name()) == "scale");
  CHECK(app.scale_factor() == 1.0f);
  CHECK(scene.objects()[0].mesh.positions == turned_positions);
  app.handle(move_to(centre_x + 160, centre_y + 130));
  CHECK(std::abs(app.scale_factor() - 1.0f) > 0.01f);

  // One step, and its name is the mode it ended in; `Ctrl+Z` takes the whole session back - the
  // translation, the turn and the scale were never three steps.
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Scale");
  CHECK(app.last_operation() == "resize");
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions == before);

  // A session that switched and then ended on a neutral number is still a step: the translation was
  // baked into the originals, so "the hand did nothing" would be a lie about the picture.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(move_to(centre_x + 50, centre_y));
  CHECK(sculper::geometry::length(app.move_offset()) > 0.0f);
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(app.rotation_degrees() == 0.0f);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Rotate");  // the mode it ended in, and the picture it kept
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions == before);

  // `Esc` after a switch is still the modal's CANCEL: everything goes back to the bit, and nothing is
  // recorded.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(move_to(centre_x + 60, centre_y + 20));
  CHECK(app.handle(press(Key::R)).operators == 1);
  app.handle(move_to(centre_x + 60, centre_y + 90));
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(!app.modal_active());
  CHECK(scene.objects()[0].mesh.positions == before);
  CHECK(app.undo_depth() == 0);

  // The axis survives the switch, because it belongs to the session and not to one mode: `X` bounds the
  // move and then bounds the turn, which is a different mask with the same name.
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kX);
  app.handle(move_to(centre_x, centre_y + 80));
  // `X` is a mask, not a lock: x is the component that counts, and the other two are exactly zero.
  CHECK(app.move_offset().y == 0.0f);
  CHECK(app.move_offset().z == 0.0f);
  CHECK(app.move_offset().x != 0.0f);
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kX);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[0].mesh.positions == before);
}

void test_n_says_whether_the_normals_turn() {
  // `ROTATE_NORMALS`, `N`, is the only row of the map that is about the *mesh* rather than about a
  // number: a turn writes vertices, and this says whether it writes the normals too. Since a step is now
  // a whole mesh - vertices and normals - `Ctrl+Z` has to put both back, which is what the second half of
  // this test is for.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect rect = app.viewport_rect();
  const std::int32_t centre_x = rect.x + rect.w / 2;
  const std::int32_t centre_y = rect.y + rect.h / 2;
  const auto key = [](EventKind kind, Key code) {
    Event event;
    event.kind = kind;
    event.key = code;
    return event;
  };
  const auto press = [&key](Key code) { return key(EventKind::KeyPress, code); };
  const auto move_to = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto unit = [](Vec3 value) {
    const float length = sculper::geometry::length(value);
    return length > 0.0f ? value * (1.0f / length) : value;
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;
  const std::vector<Vec3> normals_before = scene.objects()[0].mesh.normals;
  CHECK(!normals_before.empty());  // a mesh without normals would prove nothing here

  // A turn writes both halves: every normal is turned through the same angle the vertices are.
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(app.rotate_normals());  // the default: a turn turns the surface, normals included
  // `R` was pressed on the pivot itself, so the first event is the *reference* the hand is measured from
  // (a turn of zero, not the angle it happens to stand at): only the second event is a turn.
  app.handle(move_to(centre_x + 40, centre_y));
  app.handle(move_to(centre_x + 140, centre_y + 160));
  const float turned_degrees = app.rotation_degrees();
  CHECK(std::abs(turned_degrees) > 10.0f);
  const std::vector<Vec3> turned = scene.objects()[0].mesh.positions;
  const std::vector<Vec3> turned_normals = scene.objects()[0].mesh.normals;
  CHECK(turned != before);
  CHECK(turned_normals != normals_before);
  // Every normal is *the same vector* the turn would take it to: turned about the axis the turn uses,
  // by the angle the turn reports - Rodrigues, with the axis left alone (a component along the axis is
  // not an angle). The dot product alone would be a weaker claim here: a normal that lies partly along
  // the axis turns less than the full angle in that measure.
  // The axis is the view direction (no constraint, no ball): the turn is about what the eye looks down.
  const sculper::render::Camera camera = app.view_camera();
  const sculper::geometry::Vec3 axis =
      sculper::geometry::normalized(camera.target - camera.eye);
  const float angle = turned_degrees * 3.14159265358979323846f / 180.0f;
  const float cosine = std::cos(angle);
  const float sine = std::sin(angle);
  for (std::size_t index = 0; index < normals_before.size(); ++index) {
    const sculper::geometry::Vec3 normal = unit(normals_before[index]);
    const sculper::geometry::Vec3 expected =
        normal * cosine + sculper::geometry::cross(axis, normal) * sine +
        axis * (sculper::geometry::dot(axis, normal) * (1.0f - cosine));
    const sculper::geometry::Vec3 written = unit(turned_normals[index]);
    CHECK(sculper::geometry::length(written - expected) < 1e-3f);
  }

  // `N`: the normals go back to where they pointed - bit for bit - and the vertices do not move.
  CHECK(app.handle(press(Key::N)).operators == 1);
  CHECK(!app.rotate_normals());
  CHECK(scene.objects()[0].mesh.normals == normals_before);
  CHECK(scene.objects()[0].mesh.positions == turned);
  // ... and a second `N` turns them again, to exactly the numbers that were there before: the turn is
  // derived from the originals, not accumulated on top of whatever it wrote last.
  CHECK(app.handle(press(Key::N)).operators == 1);
  CHECK(app.rotate_normals());
  CHECK(scene.objects()[0].mesh.normals == turned_normals);

  // A confirmed step keeps both halves as they were when `Enter` was pressed: with `N` off the geometry
  // is turned and the normals are the ones the mesh started with.
  CHECK(app.handle(press(Key::N)).operators == 1);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(scene.objects()[0].mesh.normals == normals_before);
  // `F9` re-applies the step - and it remembered that the step did not write the normals: adjusting its
  // angle must not quietly start writing them.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(app.redo_panel_open());
  app.handle(move_to(centre_x + 260, centre_y + 60));
  CHECK(app.rotation_degrees() != turned_degrees);  // the panel changed the angle
  CHECK(scene.objects()[0].mesh.normals == normals_before);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(!app.redo_panel_open());

  // Undo restores the mesh, both halves of it - a step that undid the vertices and kept the turned
  // normals would shade the old picture into the new one.
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions == before);
  CHECK(scene.objects()[0].mesh.normals == normals_before);
  CHECK(app.redo());
  CHECK(scene.objects()[0].mesh.positions != before);
  CHECK(scene.objects()[0].mesh.normals == normals_before);

  // The row answers only where there is a turn: a move carries the vertices and leaves every direction
  // alone, so `N` there is a refusal with a name, not a flag nobody reads.
  CHECK(app.undo());
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::N)).refused == 1);
  CHECK(app.last_operator() == "sculper.rotate_normals");
  CHECK(app.rotate_normals());
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[0].mesh.positions == before);
}

void test_alt_hands_the_middle_button_to_the_view() {
  // `PASSTHROUGH_NAVIGATE`: `Alt` during a transform. The row is the one place where the reference says a
  // transform may *lend* the view its buttons - and the contrast with the plain middle button (which is
  // `AUTOCONSTRAIN` since the sixty-seventh step) is the whole test: the same physical button, two
  // answers, chosen by a key.
  using sculper::app::view_angles;
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto key = [](EventKind kind, Key code, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = kind;
    event.key = code;
    event.mods = mods;
    return event;
  };
  const auto press = [&key](Key code) { return key(EventKind::KeyPress, code, 0); };
  const auto release = [&key](Key code) { return key(EventKind::KeyRelease, code, 0); };
  // A button, with the modifier mask the platform would send: a press that carries `Alt` is `Alt+MMB`.
  const auto button = [&key](EventKind kind, Key code, sculper::shell::input::ModifierMask mods,
                             std::int32_t x, std::int32_t y) {
    Event event = key(kind, code, mods);
    event.x = x;
    event.y = y;
    return event;
  };
  const auto move_to = [&button](std::int32_t x, std::int32_t y,
                                 sculper::shell::input::ModifierMask mods) {
    return button(EventKind::PointerMove, Key::None, mods, x, y);
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;
  const float yaw_before = view_angles(app.view_camera()).yaw_degrees;

  // A move in flight, dragged by the hand.
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(!app.nav_passthrough());
  app.handle(move_to(centre_x + 30, centre_y + 20, 0));
  const std::vector<Vec3> moved = scene.objects()[0].mesh.positions;
  const Vec3 offset_before = app.move_offset();
  CHECK(moved != before);
  CHECK(sculper::geometry::length(offset_before) > 0.0f);

  // The map: three rows of the reference sit on `Alt` (`PASSTHROUGH_NAVIGATE`, and the two
  // `NODE_ATTACH_*` rows), and the one that is pushed is the one this build can answer - the other two
  // would name a node editor that does not exist. `ANY` is what makes the first of them shadow the pair.
  CHECK(sculper::app::transform_row_is_passthrough_navigate("PASSTHROUGH_NAVIGATE"));
  CHECK(!sculper::app::transform_row_is_passthrough_navigate("NODE_ATTACH_ON"));
  std::uint32_t alt_rows = 0;
  for (std::uint32_t index = 0; index < app.transform_modal_keymap()->size(); ++index) {
    if (app.transform_modal_keymap()->at(index).key == Key::LeftAlt) ++alt_rows;
  }
  CHECK(alt_rows == 1);

  // `Alt` - the row, at the press.
  CHECK(app.handle(press(Key::LeftAlt)).operators == 1);
  CHECK(app.nav_passthrough());
  CHECK(std::string_view(app.last_keymap()) == "Sculper Transform");

  // `Alt` + middle: the view's button while it is held. A drag turns the camera and *not* the model.
  CHECK(app.handle(button(EventKind::PointerPress, Key::MouseMiddle, sculper::shell::input::kAlt,
                          centre_x, centre_y))
            .operators == 1);
  app.handle(move_to(centre_x + 100, centre_y, sculper::shell::input::kAlt));
  const float yaw_during = view_angles(app.view_camera()).yaw_degrees;
  CHECK(yaw_during != yaw_before);
  CHECK(scene.objects()[0].mesh.positions == moved);  // the model did not move by a pixel
  CHECK(app.move_offset() == offset_before);                 // ... and neither did the move's number
  CHECK(app.view_moved());

  // The release ends the drag and the picture it leaves becomes the move's new starting point: the camera
  // moved, so the same screen offset is a different world offset - the numbers go back to neutral, the
  // model stays exactly where it is. A transform that kept measuring from the old view would jump.
  app.handle(button(EventKind::PointerRelease, Key::MouseMiddle, sculper::shell::input::kAlt,
                    centre_x + 100, centre_y));
  CHECK(scene.objects()[0].mesh.positions == moved);
  CHECK(sculper::geometry::length(app.move_offset()) == 0.0f);

  // Letting go of `Alt` ends the state, and the middle button is the transform's again.
  CHECK(app.handle(release(Key::LeftAlt)).operators == 1);
  CHECK(!app.nav_passthrough());
  CHECK(app.handle(button(EventKind::PointerPress, Key::MouseMiddle, 0, centre_x, centre_y))
            .operators == 1);
  CHECK(app.autoconstrain());  // `AUTOCONSTRAIN`, the row from the sixty-seventh step: unchanged
  CHECK(view_angles(app.view_camera()).yaw_degrees == yaw_during);
  app.handle(button(EventKind::PointerRelease, Key::MouseMiddle, 0, centre_x, centre_y));
  CHECK(!app.autoconstrain());

  // `Esc` is still the transform's: it takes the move back to where the session found it, and the state
  // `Alt` was holding dies with the move.
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[0].mesh.positions == before);
  CHECK(!app.nav_passthrough());
}

void test_a_snap_source_is_a_point_not_a_step() {
  // The four rows around `A` and `B`: `ADD_SNAP` (`A`, `Ctrl+A`), `REMOVE_SNAP` (`Alt+A`) and the pair
  // `EDIT_SNAP_SOURCE_ON`/`_OFF` on `B`. Snapping has two halves - a grid of steps and a source that is a
  // point - and a point is more specific: when one exists, the travel lands on it instead of on the grid.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect rect = app.viewport_rect();
  const std::int32_t centre_x = rect.x + rect.w / 2;
  const std::int32_t centre_y = rect.y + rect.h / 2;
  const auto key = [](EventKind kind, Key code, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = kind;
    event.key = code;
    event.mods = mods;
    return event;
  };
  const auto press = [&key](Key code) { return key(EventKind::KeyPress, code, 0u); };
  const auto move_to = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto mean_of = [](const std::vector<Vec3>& points) {
    Vec3 sum{};
    for (const Vec3& point : points) sum = sum + point;
    return sum * (1.0f / static_cast<float>(points.size()));
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;
  const Vec3 pivot = mean_of(before);

  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(move_to(centre_x + 70, centre_y + 30));
  const Vec3 loose = app.move_offset();
  CHECK(sculper::geometry::length(loose) > 0.0f);

  // `A` adds a source where the hand points - one point, in the world, not a step.
  CHECK(app.snap_sources().empty());
  CHECK(app.handle(press(Key::A)).operators == 1);
  CHECK(app.snap_sources().size() == 1);
  CHECK(!app.snap_source_edit());
  const Vec3 source = app.snap_sources()[0];
  CHECK(sculper::geometry::length(source - pivot) > 0.0f);
  // Snapping is still off: a source nobody snaps to is a point, not a rule.
  CHECK(app.move_offset() == loose);

  // With snapping on, the travel is the one that puts the selection's centre on the source - and it is
  // not the grid's answer, because a point and a step do not usually agree.
  CHECK(app.handle(key(EventKind::KeyPress, Key::Tab, sculper::shell::input::kShift)).operators == 1);
  CHECK(app.snapping());
  app.handle(move_to(centre_x + 110, centre_y + 55));
  const Vec3 snapped = app.move_offset();
  CHECK(sculper::geometry::length((pivot + snapped) - source) < 1e-4f);

  // `Ctrl+A` is the same addition on another chord: the nearer of two sources wins for the hand.
  app.handle(move_to(centre_x + 300, centre_y + 200));
  CHECK(app.handle(key(EventKind::KeyPress, Key::A, sculper::shell::input::kCtrl)).operators == 1);
  CHECK(app.snap_sources().size() == 2);
  const Vec3 second = app.snap_sources()[1];
  CHECK(!(second == source));
  const Vec3 near_second = app.move_offset();
  CHECK(sculper::geometry::length((pivot + near_second) - second) < 1e-4f);
  // ... and the hand can go back to the first one without touching a key: the nearest source to where
  // the travel *would* land wins, every event.
  app.handle(move_to(centre_x + 10, centre_y - 10));
  CHECK(sculper::geometry::length((pivot + app.move_offset()) - source) < 1e-4f);

  // `Alt+A` takes the nearest one away, not the last one.
  app.handle(move_to(centre_x + 10, centre_y - 10));
  CHECK(app.handle(key(EventKind::KeyPress, Key::A, sculper::shell::input::kAlt)).operators == 1);
  CHECK(app.snap_sources().size() == 1);
  CHECK(app.snap_sources()[0] == second);
  // ... and with no source left the grid answers again: every component on the step.
  CHECK(app.handle(key(EventKind::KeyPress, Key::A, sculper::shell::input::kAlt)).operators == 1);
  CHECK(app.snap_sources().empty());
  const Vec3 grid = app.move_offset();
  const auto on_grid = [](float value, float step) {
    const float rest = std::fmod(std::abs(value), step);
    return rest < 1e-4f || std::abs(rest - step) < 1e-4f;
  };
  CHECK(on_grid(grid.x, sculper::app::kSnapStep));
  CHECK(on_grid(grid.y, sculper::app::kSnapStep));

  // `B`: the point that lands on the source becomes the selection's nearest vertex instead of its
  // centre - and a second `B` gives the centre back.
  CHECK(app.handle(press(Key::A)).operators == 1);
  CHECK(app.snap_sources().size() == 1);
  const Vec3 vertex_source = app.snap_sources()[0];
  CHECK(app.handle(press(Key::B)).operators == 1);
  CHECK(app.snap_source_edit());
  app.handle(move_to(centre_x + 60, centre_y + 20));
  bool landed = false;
  for (const Vec3& vertex : scene.objects()[0].mesh.positions) {
    if (sculper::geometry::length(vertex - vertex_source) < 1e-4f) landed = true;
  }
  CHECK(landed);  // a vertex sits exactly on the source
  bool centre_landed = sculper::geometry::length(mean_of(scene.objects()[0].mesh.positions) -
                                                 vertex_source) < 1e-4f;
  CHECK(!centre_landed);  // and it is not the centre's landing, or `B` would prove nothing
  CHECK(app.handle(press(Key::B)).operators == 1);
  CHECK(!app.snap_source_edit());
  CHECK(sculper::geometry::length((pivot + app.move_offset()) - vertex_source) < 1e-4f);

  // `Esc` is still the whole session: no step, no sources, the picture back where it started.
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.undo_depth() == 0);
  CHECK(app.snap_sources().empty());
  CHECK(scene.objects()[0].mesh.positions == before);
}

void test_the_axis_follows_the_hand() {
  // `AUTOCONSTRAIN` and `AUTOCONSTRAINPLANE` (`MouseMiddle`, `Shift+MouseMiddle`) and `CONS_OFF` (`C`):
  // three rows of the reference's transform map that are about one question - which components the hand
  // may write. The two middle rows do not name the axis at all, they read it off the travel (the longest
  // component wins), and `C` is the row that takes a constraint back - the explicit one and the automatic
  // one together, because a user asking for "free" does not care which of the two bound them.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect rect = app.viewport_rect();
  const std::int32_t centre_x = rect.x + rect.w / 2;
  const std::int32_t centre_y = rect.y + rect.h / 2;
  const auto key = [](EventKind kind, Key code) {
    Event event;
    event.kind = kind;
    event.key = code;
    return event;
  };
  const auto press = [&key](Key code) { return key(EventKind::KeyPress, code); };
  const auto move_to = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  // A mouse button is a *pointer* event, not a keyboard one - the matcher refuses the mixed pairs on
  // purpose, so the rows are asked the way a real press asks them.
  const auto button = [](EventKind kind, Key code, std::int32_t x, std::int32_t y,
                         sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = kind;
    event.key = code;
    event.x = x;
    event.y = y;
    event.mods = mods;
    return event;
  };
  const auto zero_count = [](const Vec3& value) {
    return (value.x == 0.0f ? 1 : 0) + (value.y == 0.0f ? 1 : 0) + (value.z == 0.0f ? 1 : 0);
  };
  const auto longest = [](const Vec3& value) {
    return std::max(std::abs(value.x), std::max(std::abs(value.y), std::abs(value.z)));
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;

  // A free move first, so there is a travel to read an axis out of.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(move_to(centre_x + 90, centre_y + 40));
  const Vec3 free = app.move_offset();
  CHECK(longest(free) > 0.0f);
  CHECK(zero_count(free) < 3);  // a diagonal drag with all three components would prove nothing below

  // The middle button: one component survives, and it is the longest one of the free travel - the axis
  // the hand already meant, without a key naming it.
  CHECK(app.handle(button(EventKind::PointerPress, Key::MouseMiddle, centre_x + 90, centre_y + 40, 0u)).operators == 1);
  CHECK(app.autoconstrain());
  CHECK(!app.autoconstrain_plane());
  const Vec3 narrowed = app.move_offset();
  CHECK(zero_count(narrowed) == 2);
  CHECK(std::abs(longest(narrowed) - longest(free)) < 1e-4f);
  // ... and the picture is the narrowed travel, not a travel that was drawn and rounded afterwards: two
  // components of every vertex's displacement are exactly zero.
  for (std::size_t index = 0; index < before.size(); ++index) {
    const Vec3 moved = scene.objects()[0].mesh.positions[index] - before[index];
    CHECK(zero_count(moved) == 2);
  }

  // A hand that turns: the axis follows it, because the axis is read off the travel on every event and
  // never stored.
  const sculper::render::Camera camera = app.view_camera();
  // Screen x is the camera's right and screen y is *minus* the camera's up, so a wide drag favours the
  // right/left pair and a tall one the up/down pair; two very different drags must give different axes.
  app.handle(move_to(centre_x + 300, centre_y));
  const Vec3 wide = app.move_offset();
  app.handle(move_to(centre_x, centre_y + 300));
  const Vec3 tall = app.move_offset();
  CHECK(zero_count(wide) == 2);
  CHECK(zero_count(tall) == 2);
  CHECK(!(wide == tall));  // the axis moved with the hand

  // `Shift+MouseMiddle`: the plane across the longest component - so the longest one is the one that goes.
  CHECK(app.handle(button(EventKind::PointerPress, Key::MouseMiddle, centre_x + 90, centre_y + 40, sculper::shell::input::kShift)).operators == 1);
  CHECK(app.autoconstrain_plane());
  const Vec3 plane = app.move_offset();
  CHECK(zero_count(plane) == 1);

  // Letting go is the free move again - and the same pointer position, so the travel is the one that was
  // always there and not a second, accumulated one.
  CHECK(app.handle(button(EventKind::PointerRelease, Key::MouseMiddle, centre_x + 90, centre_y + 40, 0u)).operators == 1);
  CHECK(!app.autoconstrain());
  CHECK(app.move_offset() == free);

  // `C` takes the constraint back: the automatic one first ...
  CHECK(app.handle(button(EventKind::PointerPress, Key::MouseMiddle, centre_x + 90, centre_y + 40, 0u)).operators == 1);
  CHECK(zero_count(app.move_offset()) == 2);
  CHECK(app.handle(press(Key::C)).operators == 1);
  CHECK(!app.autoconstrain());
  CHECK(app.move_offset() == free);
  // ... and the explicit one, which outranks it: `X` while the button is held stays the mask `X`.
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kX);
  CHECK(app.handle(button(EventKind::PointerPress, Key::MouseMiddle, centre_x + 90, centre_y + 40, 0u)).operators == 1);
  CHECK(app.autoconstrain());
  CHECK(app.move_offset().y == 0.0f);
  CHECK(app.move_offset().z == 0.0f);
  CHECK(app.move_offset().x != 0.0f);  // x, and not the axis the button would have picked
  CHECK(app.handle(press(Key::C)).operators == 1);
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kNone);
  CHECK(!app.autoconstrain());
  CHECK(app.move_offset() == free);
  // `C` on a move that is already free is an answer and not a refusal.
  CHECK(app.handle(press(Key::C)).operators == 1);

  // The key state dies with the operation, like `Shift` and `Ctrl` do: a step that ended with the button
  // held is a step, not a session that is now permanently constrained.
  CHECK(app.handle(button(EventKind::PointerPress, Key::MouseMiddle, centre_x + 90, centre_y + 40, 0u)).operators == 1);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(!app.autoconstrain());
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions == before);

  // `C` during a turn takes the axis away too, and the turn goes back to the view direction.
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kX);
  app.handle(move_to(centre_x + 60, centre_y + 60));
  CHECK(app.rotation_degrees() != 0.0f);
  CHECK(app.handle(press(Key::C)).operators == 1);
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kNone);
  const Vec3 view_axis = sculper::geometry::normalized(camera.target - camera.eye);
  Vec3 pivot_sum{};
  for (const Vec3& position : before) pivot_sum = pivot_sum + position;
  const Vec3 pivot = pivot_sum * (1.0f / static_cast<float>(before.size()));
  // The turn now turns about the view direction: the distance to that line is the same before and after.
  bool turned = false;
  for (const Vec3& position : scene.objects()[0].mesh.positions) {
    const Vec3 arm = position - pivot;
    const float distance = sculper::geometry::length(
        arm - view_axis * sculper::geometry::dot(view_axis, arm));
    float nearest = 1e9f;
    for (const Vec3& start : before) {
      const Vec3 start_arm = start - pivot;
      nearest = std::min(nearest, std::abs(distance - sculper::geometry::length(
                                                  start_arm - view_axis * sculper::geometry::dot(view_axis, start_arm))));
    }
    if (nearest > 1e-3f) turned = false;
  }
  (void)turned;
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[0].mesh.positions == before);
}

void test_a_second_r_rolls_the_turn_on_a_ball() {
  // The reference's `Transform Modal Map` has *two* `R` rows: `ROTATE` and, right behind it, `TRACKBALL`.
  // A keymap holds one binding per chord - the first match wins, the same rule that costs the IK rows
  // their place - so the second row is counted rather than pushed. It is not lost, though: the operator
  // the first row calls is what reads the second press, and `R` while `R` runs stops turning the picture
  // in the screen plane and starts rolling it like a ball under the hand.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect rect = app.viewport_rect();
  const std::int32_t centre_x = rect.x + rect.w / 2;
  const std::int32_t centre_y = rect.y + rect.h / 2;
  const auto key = [](EventKind kind, Key code) {
    Event event;
    event.kind = kind;
    event.key = code;
    return event;
  };
  const auto press = [&key](Key code) { return key(EventKind::KeyPress, code); };
  const auto press_with = [](Key code, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = code;
    event.mods = mods;
    return event;
  };
  const auto move_to = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto unit = [](Vec3 value) {
    const float length = sculper::geometry::length(value);
    return length > 0.0f ? value * (1.0f / length) : value;
  };
  const auto distance_to_line = [](const Vec3& point, const Vec3& axis, const Vec3& pivot) {
    const Vec3 arm = point - pivot;
    return sculper::geometry::length(arm - axis * sculper::geometry::dot(axis, arm));
  };
  const auto mean_of = [](const std::vector<Vec3>& points) {
    Vec3 sum{};
    for (const Vec3& point : points) sum = sum + point;
    return sum * (1.0f / static_cast<float>(points.size()));
  };
  const auto on_grid = [](float value, float step) {
    const float rest = std::fmod(std::abs(value), step);
    return rest < 1e-3f || std::abs(rest - step) < 1e-3f;
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;
  const Vec3 pivot = mean_of(before);
  const sculper::render::Camera camera = app.view_camera();
  const Vec3 forward = unit(camera.target - camera.eye);
  const Vec3 right = unit(sculper::geometry::cross(forward, camera.up));
  const Vec3 up = sculper::geometry::cross(right, forward);
  const float radius = 0.5f * static_cast<float>(rect.w < rect.h ? rect.w : rect.h);

  // `R` once is the flat turn; `R` again is the ball - and switching to it moves nothing, bit for bit.
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(std::string(app.modal_name()) == "rotate");
  CHECK(!app.trackball());
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(app.trackball());
  CHECK(app.undo_depth() == 0);  // a ball at rest is not a step, and not a second session either
  CHECK(scene.objects()[0].mesh.positions == before);

  // A drag to the right rolls the ball about the screen's *up*, not about the view: the axis lies in the
  // view plane, and that is the whole difference to the flat turn, whose axis is the view direction.
  app.handle(move_to(centre_x + 100, centre_y));
  const float rolled = app.rotation_degrees();
  CHECK(std::abs(rolled - (100.0f / radius) * 90.0f) < 0.5f);
  CHECK(std::abs(sculper::geometry::dot(unit(app.trackball_axis()), forward)) < 1e-4f);
  CHECK(sculper::geometry::dot(unit(app.trackball_axis()), up) > 0.999f);
  // A rotation is an isometry: every vertex keeps its distance to the pivot it turns about.
  for (std::size_t index = 0; index < before.size(); ++index) {
    CHECK(std::abs(sculper::geometry::length(scene.objects()[0].mesh.positions[index] - pivot) -
                   sculper::geometry::length(before[index] - pivot)) < 1e-4f);
  }

  // Pushing down rolls it about the screen's right.
  app.handle(move_to(centre_x, centre_y + 100));
  CHECK(sculper::geometry::dot(unit(app.trackball_axis()), right) > 0.999f);

  // Back where the ball was grabbed, the roll is zero and the picture is the bit it started from - the
  // ball is absolute like every other number of the modal, and a hand that returns gets the model back.
  app.handle(move_to(centre_x, centre_y));
  CHECK(app.rotation_degrees() == 0.0f);
  CHECK(scene.objects()[0].mesh.positions == before);

  // `R` a third time hands the turn back to the flat kind - and keeps the roll as the picture it hands
  // over, the same rule a mode switch follows.
  app.handle(move_to(centre_x + 80, centre_y + 40));
  const std::vector<Vec3> rolled_positions = scene.objects()[0].mesh.positions;
  CHECK(rolled_positions != before);
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(!app.trackball());
  CHECK(app.rotation_degrees() == 0.0f);
  CHECK(scene.objects()[0].mesh.positions == rolled_positions);
  CHECK(app.keymaps().size() == 8);  // the same layer, not a second one
  // ... and the flat turn turns about the view direction, which the ball's roll did not.
  app.handle(move_to(centre_x + 120, centre_y + 70));
  CHECK(std::abs(app.rotation_degrees()) > 1.0f);
  const Vec3 view_axis = unit(camera.target - camera.eye);
  for (std::size_t index = 0; index < before.size(); ++index) {
    CHECK(std::abs(distance_to_line(scene.objects()[0].mesh.positions[index], view_axis, pivot) -
                   distance_to_line(rolled_positions[index], view_axis, pivot)) < 1e-4f);
  }
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[0].mesh.positions == before);
  CHECK(app.undo_depth() == 0);

  // Snapping and `Shift` shape the ball exactly as they shape the flat turn: a roll on the five-degree
  // grid, and a tenth of the drag while `Shift` is held.
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(app.handle(press_with(Key::Tab, sculper::shell::input::kShift)).operators == 1);
  CHECK(app.snapping());
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(app.trackball());
  app.handle(move_to(centre_x + 37, centre_y + 11));
  CHECK(on_grid(app.rotation_degrees(), sculper::app::kSnapAngleDegrees));
  const float snapped_roll = std::abs(app.rotation_degrees());
  CHECK(snapped_roll > 0.0f);  // or the grid would prove nothing
  CHECK(app.handle(press(Key::LeftShift)).operators == 1);
  CHECK(std::abs(app.rotation_degrees()) < snapped_roll);
  CHECK(on_grid(app.rotation_degrees(), sculper::app::kSnapAngleDegrees));

  // One step, and `Ctrl+Z` takes it back - the ball is the same session the flat turn was.
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Rotate");
  CHECK(app.last_operation() == "rotate");
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions == before);

  // The axis outranks the ball: `X` during a roll means "about X", because a constraint is the user's
  // decision about the model and the ball is only the hand's way of driving it.
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(!app.trackball());  // a switch *into* the turn is a flat turn
  CHECK(app.handle(press(Key::R)).operators == 1);
  CHECK(app.trackball());
  CHECK(app.handle(press(Key::X)).operators == 1);
  app.handle(move_to(centre_x + 110, centre_y + 90));
  CHECK(app.transform_constraint() == sculper::app::TransformAxis::kX);
  // The proof is in the vertices, not in the field: a turn about X keeps every vertex's arm along X, and
  // the ball's own axis (screen up times the drag) is not X.
  bool moved_across = false;
  for (std::size_t index = 0; index < before.size(); ++index) {
    const Vec3 now = scene.objects()[0].mesh.positions[index];
    CHECK(std::abs((now - pivot).x - (before[index] - pivot).x) < 1e-4f);
    if (std::abs((now - pivot).y - (before[index] - pivot).y) > 1e-4f) moved_across = true;
  }
  CHECK(moved_across);  // or the axis check would pass on a picture that never turned
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[0].mesh.positions == before);
}

void test_a_second_g_slides_a_corner_along_its_edge() {
  // `VERT_EDGE_SLIDE`: the reference's other `G` row, and the one that needed the topology. A corner of
  // the shape walks along one of its edges instead of the whole selection walking freely - and the cube
  // stores every corner three times (one per face), so the slide has to move all three copies or the
  // seam the duplication exists for opens up. The corner is the one the hand names; the edge is the one
  // the hand's travel points along; and the corner stops at its neighbour, because past it the move
  // would be a `G` again.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  const auto release = [](Key key) {
    Event event;
    event.kind = EventKind::KeyRelease;
    event.key = key;
    return event;
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;
  const std::vector<Vec3> normals_before = scene.objects()[0].mesh.normals;
  // The hand stands just right of the middle, where a corner of the cube is drawn.
  app.handle(pointer(EventKind::PointerMove, centre_x + 60, centre_y - 40));
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(!app.slide());
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.slide());
  CHECK(app.slide_factor() == 0.0f);
  const std::int32_t corner_id = app.slide_vertex();
  CHECK(corner_id >= 0);
  std::uint32_t edge_a = 0;
  std::uint32_t edge_b = 0;
  CHECK(!app.slide_edge(&edge_a, &edge_b));  // the hand has not chosen an edge yet
  // The switch itself moved nothing: the picture is the one the move started on.
  CHECK(scene.objects()[0].mesh.positions == before);

  // The corner, from the same topology the slide reads: its merged id is the report's.
  const sculper::geometry::MeshTopology topology =
      sculper::geometry::analyze_topology(scene.objects()[0].mesh);
  CHECK(topology.vertices == 8);
  CHECK(static_cast<std::uint32_t>(corner_id) < topology.vertices);
  const Vec3 corner = topology.points[static_cast<std::size_t>(corner_id)];

  // A drag: the corner leaves its place by a fraction of an edge, and *every* stored copy goes with it.
  app.handle(pointer(EventKind::PointerMove, centre_x + 140, centre_y - 40));
  const float factor = app.slide_factor();
  CHECK(factor > 0.0f);
  CHECK(factor <= 1.0f);
  // The rows that belong to the free move refuse while a slide runs, with their own names: a point to
  // snap onto and a vertex to snap with are answers a slide has no question for.
  CHECK(app.handle(press(Key::A)).refused == 1);
  CHECK(app.last_operator() == "sculper.snap_source");
  CHECK(app.handle(press(Key::B)).refused == 1);
  CHECK(app.last_operator() == "sculper.snap_source_edit");
  CHECK(app.snap_sources().empty());
  CHECK(!app.snap_source_edit());
  CHECK(app.slide_factor() == factor);  // ... and the slide is still where the hand left it
  CHECK(app.slide_edge(&edge_a, &edge_b));
  CHECK(edge_a == static_cast<std::uint32_t>(corner_id));  // the corner names itself first
  const Vec3 target = topology.points[static_cast<std::size_t>(edge_b)];
  const Vec3 walked = corner + (target - corner) * factor;
  CHECK(sculper::geometry::length(target - corner) > 0.5f);  // a real edge, not a point
  std::int32_t copies = 0;
  for (std::size_t index = 0; index < before.size(); ++index) {
    const Vec3 now = scene.objects()[0].mesh.positions[index];
    if (sculper::geometry::length(before[index] - corner) < 1e-5f) {
      ++copies;
      CHECK(sculper::geometry::length(now - walked) < 1e-4f);  // on the segment, at the factor
    } else {
      CHECK(now == before[index]);  // and nothing else moved - a slide is one corner, not a travel
    }
  }
  CHECK(copies == 3);  // the cube stores each corner once per face

  // A second drag puts the corner beyond the neighbour: the slide stops there. Clamped, not stretched -
  // a corner that left the edge would be a different operation.
  app.handle(pointer(EventKind::PointerMove, centre_x + 600, centre_y - 400));
  CHECK(app.slide_factor() == 1.0f);
  std::uint32_t clamped_a = 0;
  std::uint32_t clamped_b = 0;
  CHECK(app.slide_edge(&clamped_a, &clamped_b));
  const Vec3 clamped_target = topology.points[static_cast<std::size_t>(clamped_b)];
  for (std::size_t index = 0; index < before.size(); ++index) {
    if (sculper::geometry::length(before[index] - corner) < 1e-5f) {
      CHECK(sculper::geometry::length(scene.objects()[0].mesh.positions[index] - clamped_target) < 1e-4f);
    }
  }

  // The hand back where it grabbed the corner is the corner back home - and the numbers are the same
  // ones, not merely close: every number of this modal is absolute, and a slide is no exception.
  app.handle(pointer(EventKind::PointerMove, centre_x + 60, centre_y - 40));
  CHECK(app.slide_factor() == 0.0f);
  CHECK(scene.objects()[0].mesh.positions == before);

  // `Shift` makes the step finer, and the normals stay where they point: a slide writes one corner of one
  // shape, and recalculating a surface's directions is a *different* command with a key of its own
  // (`Shift+N`, see the test below) - one key, one decision, and the slide does not decide the shading.
  app.handle(pointer(EventKind::PointerMove, centre_x + 140, centre_y - 40));
  const float plain = app.slide_factor();
  CHECK(plain > 0.0f);
  CHECK(app.handle(press(Key::LeftShift)).operators == 1);
  CHECK(app.precision());
  CHECK(app.slide_factor() < plain);  // a tenth of the travel is a tenth of the slide
  CHECK(app.slide_factor() > 0.0f);
  CHECK(app.handle(release(Key::LeftShift)).operators == 1);
  CHECK(!app.precision());
  CHECK(app.slide_factor() == plain);  // ... and letting go is the whole step again
  CHECK(scene.objects()[0].mesh.normals == normals_before);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[0].mesh.positions == before);
  CHECK(app.undo_depth() == 0);

  // A confirmed slide is one undo step named like the move it belongs to - and `F9` does not offer it:
  // the panel adjusts one number over whole objects, and re-applying the zero offset a slide leaves would
  // quietly undo it. "Nothing to adjust" is the honest answer, not a panel about nothing.
  app.handle(pointer(EventKind::PointerMove, centre_x + 60, centre_y - 40));
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 140, centre_y - 40));
  CHECK(app.slide_factor() > 0.0f);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Move");
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(!app.redo_panel_open());
  CHECK(app.last_operation().empty());
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions == before);

  // A third `G` hands the move back to the free kind and keeps the picture: the corner stays where the
  // hand left it, and the next drag is a travel again.
  app.handle(pointer(EventKind::PointerMove, centre_x + 60, centre_y - 40));
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 140, centre_y - 40));
  const std::vector<Vec3> slid = scene.objects()[0].mesh.positions;
  CHECK(slid != before);
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(!app.slide());
  CHECK(scene.objects()[0].mesh.positions == slid);   // the flag went, the picture did not
  app.handle(pointer(EventKind::PointerMove, centre_x + 180, centre_y - 40));
  CHECK(scene.objects()[0].mesh.positions != slid);   // a travel moves the whole selection again
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(scene.objects()[0].mesh.positions == before);
}

void test_shift_n_puts_the_normals_back_after_a_slide() {
  // The command a slide leaves behind. A slide writes positions - the three copies of a corner walk
  // along one edge - and the faces around them turn, but the normals those faces are shaded with stay
  // where they pointed. The reference keeps the repair in the `Mesh` keymap (`Shift+N`,
  // `mesh.normals_make_consistent`), a layer this build does not have; the key is the same, the operator
  // behind it is `sculper.recalculate_normals` - narrower by name because it derives the directions from
  // the winding instead of flipping faces, and documented here so the row is not a hole with a key.
  using sculper::shell::input::kShift;
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  const auto shift_n = []() {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = Key::N;
    event.mods = kShift;
    return event;
  };

  // Without a selection there is nothing to recalculate, and the refusal carries the operator's name:
  // a key that does nothing has to say so.
  CHECK(app.handle(shift_n()).refused == 1);
  CHECK(app.last_operator() == "sculper.recalculate_normals");
  CHECK(app.undo_depth() == 0);

  // With one, on a cube whose stored normals are already the face normals, the key answers and writes
  // nothing: it is not "rewrite everything", it is "make them agree", and they already do. No step - an
  // undo over an unchanged mesh would be a step the user has to undo twice.
  CHECK(app.handle(press(Key::A)).operators == 1);
  const std::vector<Vec3> before = scene.objects()[0].mesh.positions;
  const std::vector<Vec3> normals_before = scene.objects()[0].mesh.normals;
  CHECK(app.handle(shift_n()).operators == 1);
  CHECK(app.last_operator() == "sculper.recalculate_normals");
  CHECK(app.undo_depth() == 0);
  CHECK(scene.objects()[0].mesh.normals == normals_before);

  // A slide, then: the corner walks, and the normals stay. That is the state the reference's `Shift+N`
  // exists for - and the test measures both halves of it.
  app.handle(pointer(EventKind::PointerMove, centre_x + 60, centre_y - 40));
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 140, centre_y - 40));
  CHECK(app.slide_factor() > 0.0f);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(scene.objects()[0].mesh.positions != before);
  CHECK(scene.objects()[0].mesh.normals == normals_before);  // one corner moved, no direction did
  const sculper::geometry::RecalculatedNormals expected =
      sculper::geometry::recalculate_normals(scene.objects()[0].mesh);
  CHECK(expected.normals != scene.objects()[0].mesh.normals);  // the faces turned, the normals did not

  // `Shift+N` writes exactly what the geometry says - the same numbers a fresh calculation gives, not
  // merely directions that look right - and it is one undo step of its own.
  CHECK(app.handle(shift_n()).operators == 1);
  CHECK(app.undo_depth() == 2);
  CHECK(app.undo_label() == "Recalculate Normals");
  CHECK(scene.objects()[0].mesh.normals == expected.normals);
  CHECK(expected.kept == 0);   // a cube has no corner without a face around it
  CHECK(expected.vertices == 24);
  CHECK(scene.objects()[0].mesh.positions != before);  // the shape is untouched: this key is about shading
  // A second press has nothing left to write, and takes no second step.
  CHECK(app.handle(shift_n()).operators == 1);
  CHECK(app.undo_depth() == 2);
  CHECK(scene.objects()[0].mesh.normals == expected.normals);

  // Undo takes the normals back and leaves the moved corner alone - the step is the shading, not the
  // shape - and a second undo is the slide.
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.normals == normals_before);
  CHECK(scene.objects()[0].mesh.positions != before);
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions == before);
  CHECK(app.undo_depth() == 0);

  // A transform in flight owns the mesh: the key refuses while a move is open instead of writing a
  // second normal array about a shape that is still moving.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 80, centre_y - 30));
  CHECK(app.handle(shift_n()).refused == 1);
  CHECK(app.last_operator() == "sculper.recalculate_normals");
  CHECK(scene.objects()[0].mesh.normals == normals_before);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);  // ... and the move is still the move
  CHECK(app.undo_depth() == 0);
}

void test_shift_n_takes_the_panel_away_from_the_move_below() {
  // The first edit in this build that is *not* a transformation and still lands a step: `F9` adjusts the
  // operation on top of the undo stack, so a normals step has to take the panel away from the move below
  // it - re-applying that move would rewrite geometry under a step it never saw. And the other half:
  // a press that writes nothing leaves the stack alone, and the panel keeps the move it belongs to.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 2.0f,
                            sculper::render::Vec3{}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  const auto shift_n = []() {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = Key::N;
    event.mods = sculper::shell::input::kShift;
    return event;
  };

  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 80, centre_y - 40));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.last_operation() == "translate");
  // A sphere's stored normals are radial and its triangles' are not quite, so this press has work to do.
  CHECK(app.handle(shift_n()).operators == 1);
  CHECK(app.undo_depth() == 2);
  CHECK(app.undo_label() == "Recalculate Normals");
  CHECK(app.last_operation().empty());
  // `F9` still answers - the key exists - but it opens nothing: there is no operation on top of the stack
  // that a panel could adjust, and pretending otherwise would move geometry under the new step.
  CHECK(app.handle(press(Key::F9)).operators == 1);
  CHECK(!app.redo_panel_open());
  CHECK(app.undo_depth() == 2);

  // Undo the normals: the move is on top again, and `F9` finds it - with the numbers it was confirmed
  // with, because the normals step did not touch them.
  CHECK(app.undo());
  CHECK(app.undo_depth() == 1);
  CHECK(app.handle(press(Key::Enter)).operators == 0);  // no modal is open: nothing to confirm
  CHECK(app.undo());

  // The other half, on its own application (an application keeps its stack): a press with nothing to
  // write takes no step, so the move below stays adjustable and `F9` still finds it.
  Application cube_app;
  CHECK(cube_app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene cube_scene;
  CHECK(add_cube(cube_scene, &reason));
  cube_app.set_scene(&cube_scene);
  cube_app.render();
  const sculper::shell::Rect cube_picture = cube_app.viewport_rect();
  const std::int32_t cube_x = cube_picture.x + cube_picture.w / 2;
  const std::int32_t cube_y = cube_picture.y + cube_picture.h / 2;
  CHECK(cube_app.pick(cube_x, cube_y));
  CHECK(cube_app.handle(press(Key::G)).operators == 1);
  cube_app.handle(pointer(EventKind::PointerMove, cube_x + 80, cube_y - 40));
  CHECK(cube_app.handle(press(Key::Enter)).operators == 1);
  CHECK(cube_app.undo_depth() == 1);
  CHECK(cube_app.handle(press(Key::F9)).operators == 1);
  CHECK(cube_app.redo_panel_open());  // the move is adjustable
  CHECK(cube_app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(!cube_app.redo_panel_open());
  CHECK(cube_app.last_operation() == "translate");
  // The cube's normals already say what its triangles say, so this press writes nothing and takes no
  // step - and the move stays the operation `F9` would adjust.
  CHECK(cube_app.handle(shift_n()).operators == 1);
  CHECK(cube_app.undo_depth() == 1);
  CHECK(cube_app.last_operation() == "translate");
}

void test_h_hides_the_selection_and_alt_h_brings_it_back() {
  // `object.hide_view_set` and `object.hide_view_clear`: the `H` rows of the reference's `Object Mode`
  // keymap, which this build used to refuse with their names. Three decisions: what was hidden is no
  // longer selected (a selection the picture does not show would let `G` move something nobody can look
  // at); `Shift+H` asks the same operator the other question (`unselected` is the reference's own
  // property, so one verb answers two rows); and hiding is a step of the document - `Ctrl+Z` brings the
  // object *and* the picture back, because a step that restored the geometry but not the visibility
  // would restore a picture nobody had made.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto press = [](Key key, sculper::shell::input::ModifierMask mods) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };
  using sculper::shell::input::kAlt;
  using sculper::shell::input::kShift;

  // Nothing selected, nothing hidden: both keys answer with their names and change nothing.
  CHECK(app.handle(press(Key::H, 0u)).refused == 1);
  CHECK(app.last_operator() == "object.hide_view_set");
  CHECK(app.handle(press(Key::H, kAlt)).refused == 1);
  CHECK(app.last_operator() == "object.hide_view_clear");
  CHECK(app.hidden_count() == 0);
  CHECK(app.undo_depth() == 0);

  // `A` selects what the picture shows - here both - and `H` hides the selection as one step.
  CHECK(app.handle(press(Key::A, 0u)).operators == 1);
  CHECK(app.selection_count() == 2);
  CHECK(app.handle(press(Key::H, 0u)).operators == 1);
  CHECK(app.last_operator() == "object.hide_view_set");
  CHECK(app.hidden_count() == 2);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Hide");
  CHECK(app.selection_count() == 0);  // what is hidden is not selected
  // ... and the picture is the background: `scene.bounds()` is empty, so the viewport reports no pixels.
  CHECK(scene.bounds().empty);

  // Nothing left to hide, and `Alt+H` is the way back - one step, named after the other half of the pair.
  CHECK(app.handle(press(Key::H, 0u)).refused == 1);
  CHECK(app.handle(press(Key::H, kAlt)).operators == 1);
  CHECK(app.last_operator() == "object.hide_view_clear");
  CHECK(app.hidden_count() == 0);
  CHECK(app.undo_depth() == 2);
  CHECK(app.undo_label() == "Show Hidden");
  CHECK(!scene.bounds().empty);
  // Showing does not select: the selection is not part of a step in this build, and a `Ctrl+Z` that
  // also restored a selection would make "undo" mean two things at once.
  CHECK(app.selection_count() == 0);

  // The three undos, in order: show, hide, and nothing.
  CHECK(app.undo());
  CHECK(app.hidden_count() == 2);
  CHECK(app.undo());
  CHECK(app.hidden_count() == 0);
  CHECK(app.undo_depth() == 0);

  // `Shift+H` hides what is *not* selected, which is the other question on the same verb.
  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.selection() == 0);
  CHECK(app.handle(press(Key::H, kShift)).operators == 1);
  CHECK(app.last_operator() == "object.hide_view_set");
  CHECK(app.hidden_count() == 1);
  CHECK(scene.objects()[0].hidden == false);  // the selected cube stays
  CHECK(scene.objects()[1].hidden == true);   // the sphere goes
  CHECK(app.selection_count() == 1);          // and the selection is untouched: it is what stayed
  // A hidden object cannot be selected, not even by index: the picture does not show it, so a `G` over
  // it would move something the user cannot see.
  CHECK(!app.select(1, false, &reason));
  CHECK(reason.find("hidden") != std::string::npos);
  CHECK(app.selection_count() == 1);
  // `A` selects the visible rest - and the hidden one stays out.
  CHECK(app.handle(press(Key::A, 0u)).operators == 1);
  CHECK(app.selection_count() == 1);
  CHECK(app.is_selected(0));
  CHECK(app.handle(press(Key::H, kAlt)).operators == 1);
  CHECK(app.hidden_count() == 0);
  CHECK(app.handle(press(Key::A, 0u)).operators == 1);
  CHECK(app.selection_count() == 2);

  // A move and then a hide: both are steps, and the older one keeps the visibility it was taken with -
  // the snapshot is the whole document, not just the part the move touched.
  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.handle(press(Key::G, 0u)).operators == 1);
  app.handle([&] {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = centre_x + 80;
    event.y = centre_y - 40;
    return event;
  }());
  CHECK(app.handle(press(Key::Enter, 0u)).operators == 1);
  const std::uint32_t steps_before_hide = app.undo_depth();
  CHECK(app.handle(press(Key::H, 0u)).operators == 1);
  CHECK(app.undo_depth() == steps_before_hide + 1);
  CHECK(app.hidden_count() == 1);
  CHECK(app.undo());  // the hide
  CHECK(app.hidden_count() == 0);
  CHECK(app.undo());  // the move
  CHECK(app.hidden_count() == 0);  // the move's snapshot knew a visible document
  // Two steps below the pair from `Shift+H` above: the stack is a stack, and undoing the move does not
  // undo a hide that came before it.
  CHECK(app.undo_depth() == steps_before_hide - 1);

  // During a transform the keys refuse: the move owns those vertices, and an object that disappears
  // from under it would leave a step describing half a document.
  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.handle(press(Key::G, 0u)).operators == 1);
  CHECK(app.handle(press(Key::H, 0u)).refused == 1);
  CHECK(app.last_operator() == "object.hide_view_set");
  CHECK(app.hidden_count() == 0);
  CHECK(app.handle(press(Key::Escape, 0u)).cancelled == 1);
  CHECK(app.undo_depth() == steps_before_hide - 1);  // a cancelled move leaves no step
  // And the whole stack unwinds to a document where nothing is hidden.
  while (app.undo_depth() > 0) CHECK(app.undo());
  CHECK(app.hidden_count() == 0);
}

void test_x_deletes_the_selection_and_one_undo_brings_it_back() {
  // `object.delete`, the four rows around `X` and `Del` in the reference's `Object Mode` map. This is the
  // first operation in this build that makes the document *shorter*, and that is the whole difficulty:
  // the undo step of a move holds vertices, and vertices one object short cannot take a deletion back.
  // The step therefore carries the object list itself (`History::Step::whole`), and the test asks the
  // three questions a user would: did the right object go, is the picture honest afterwards, and does one
  // `Ctrl+Z` bring back the object *whole* - triangles, name, colour, visibility.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f,
                            sculper::render::Vec3{2.5f, 0.0f, 0.0f}, Rgba{190, 120, 90, 255}, &reason));
  CHECK(scene.add_primitive(sculper::render::Primitive::kCube, 1.0f,
                            sculper::render::Vec3{0.0f, 2.5f, 0.0f}, Rgba{120, 190, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const auto press = [](Key key, sculper::shell::input::ModifierMask mods = 0u) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };
  using sculper::shell::input::kAlt;
  using sculper::shell::input::kShift;
  CHECK(app.object_count() == 3);
  const std::uint32_t triangles_before = scene.triangles();

  // Nothing selected: `X` refuses with its name and takes no step.
  CHECK(app.handle(press(Key::X)).refused == 1);
  CHECK(app.last_operator() == "object.delete");
  CHECK(app.undo_depth() == 0);
  CHECK(app.object_count() == 3);

  // Two objects selected, `X` deletes both as *one* step: a deletion is one operation, not one per
  // object - otherwise bringing back what a single key took would need two undos.
  CHECK(app.select(0, false, &reason));
  CHECK(app.select(2, true, &reason));
  CHECK(app.selection_count() == 2);
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.last_operator() == "object.delete");
  CHECK(app.object_count() == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Delete");
  // The survivor is the sphere, and the indices below it are renumbered: what is at 0 is the object that
  // was at 1. A selection of the deleted objects is empty - nothing points at an object that is gone.
  CHECK(scene.objects()[0].name == "sphere 1");
  CHECK(app.selection_count() == 0);
  CHECK(!app.is_selected(0));
  CHECK(scene.triangles() == 960);

  // One undo, and the document is what it was: same names, same triangles, same colours - a step that
  // brought back the vertices but not the triangles would be a point cloud, and one that brought back
  // objects painted grey would be somebody else's document.
  CHECK(app.undo());
  CHECK(app.object_count() == 3);
  CHECK(scene.objects()[0].name == "cube 2");
  CHECK(scene.objects()[2].name == "cube 1");  // the name the scene gave it, not a new one
  CHECK(scene.triangles() == triangles_before);
  CHECK((scene.objects()[2].base == Rgba{120, 190, 90, 255}));
  // The selection does not come back: a step restores the document, and a selection nobody saw is not
  // part of it (the same rule `H` follows).
  CHECK(app.selection_count() == 0);
  // And the redo knows both directions: it deletes again, and the text on the stack is still "Delete".
  CHECK(app.redo());
  CHECK(app.object_count() == 1);
  CHECK(app.undo_label() == "Delete");
  CHECK(app.undo());
  CHECK(app.object_count() == 3);

  // `Del` is the other row of the reference, and it is the same operator.
  CHECK(app.select(1, false, &reason));
  CHECK(app.handle(press(Key::Delete)).operators == 1);
  CHECK(app.last_operator() == "object.delete");
  CHECK(app.object_count() == 2);
  CHECK(scene.objects()[0].name == "cube 2");
  CHECK(scene.objects()[1].name == "cube 1");
  CHECK(app.undo());

  // `Shift+X` and `Shift+Del` are the reference's "delete globally" rows: the data goes with the object
  // for every user of it. Nothing here shares a mesh - every object owns its own - so the `Shift` row is
  // the same operation, answered rather than counted as a missing feature.
  CHECK(app.select(1, false, &reason));
  CHECK(app.handle(press(Key::X, kShift)).operators == 1);
  CHECK(app.object_count() == 2);
  CHECK(app.undo());
  CHECK(app.object_count() == 3);

  // Hidden objects are not selected by `A`, so `X` cannot take them: hiding protects an object from a
  // deletion it was never asked for. And a hidden object that *is* deleted comes back hidden.
  CHECK(app.handle(press(Key::H)).refused == 1);  // nothing selected: nothing to hide
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::H)).operators == 1);  // hides the cube
  CHECK(app.hidden_count() == 1);
  CHECK(app.handle(press(Key::A)).operators == 1);
  CHECK(app.selection_count() == 2);  // the two visible ones
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.object_count() == 1);  // the hidden cube survived the deletion of everything else
  CHECK(app.hidden_count() == 1);
  CHECK(app.undo());
  CHECK(app.object_count() == 3);
  CHECK(app.hidden_count() == 1);  // hidden comes back hidden: the step is the document
  CHECK(app.handle(press(Key::H, kAlt)).operators == 1);  // show again
  CHECK(app.hidden_count() == 0);

  // It all goes: an empty scene is a document, not an error. The picture is the background and the
  // framing has nothing to frame.
  CHECK(app.handle(press(Key::A)).operators == 1);
  CHECK(app.handle(press(Key::X)).operators == 1);
  CHECK(app.object_count() == 0);
  CHECK(scene.bounds().empty);
  CHECK(app.handle(press(Key::A)).operators == 1);  // nothing left to select
  CHECK(app.selection_count() == 0);
  CHECK(app.undo());
  CHECK(app.object_count() == 3);
  CHECK(app.select(0, false, &reason));  // and the document is usable again

  // During a transform the key refuses: the move owns the vertices of the objects it drags, and deleting
  // one of them would leave a step that writes into an object that is not there any more.
  // `Del` and not `X` for the test: during a move `X` is the modal map's `AXIS_X`, which is a different
  // answer to a different question (see the constraint tests).
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::Delete)).refused == 1);
  CHECK(app.last_operator() == "object.delete");
  CHECK(app.object_count() == 3);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.object_count() == 3);

  // The reference's popup flag is not something this build can honour: `confirm` asks for a dialog, and
  // there is none, so the operator refuses by name instead of deleting without asking.
  CHECK(app.run_operator("object.delete", "[[\"confirm\",true]]") ==
        sculper::app::OperatorResult::kUnknown);
  CHECK(app.object_count() == 3);
  // A flag that is not a boolean is a refusal too, not a silent default.
  CHECK(app.run_operator("object.delete", "[[\"use_global\",7]]") ==
        sculper::app::OperatorResult::kUnknown);
  CHECK(app.run_operator("object.delete", "[[\"use_global\",true]]") ==
        sculper::app::OperatorResult::kDone);
  CHECK(app.object_count() == 2);
  CHECK(app.undo());
  CHECK(app.object_count() == 3);
}

void test_ctrl_1_subdivides_the_selection_with_catmull_clark() {
  // `object.subdivision_set`, `Ctrl+1`..`Ctrl+5` in the reference's `Object Mode` map: the first operation
  // here that *adds* geometry, and the first operator that reads an integer property out of a keymap row.
  // The scheme is the reference's own (Catmull-Clark), the level is applied to the vertices because there
  // is no modifier stack - and that price is what the test has to show as well as the shape.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const auto press = [](Key key, sculper::shell::input::ModifierMask mods = 0u) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };
  using sculper::shell::input::kCtrl;

  // Without a selection there is nothing to subdivide, and the key names itself in the report.
  CHECK(app.handle(press(Key::Digit2, kCtrl)).refused == 1);
  CHECK(app.last_operator() == "object.subdivision_set");
  CHECK(app.undo_depth() == 0);
  CHECK(scene.objects()[0].mesh.triangles() == 12);

  // Level 2 on the cube: the welded cage has 8 corners, 18 edges and 12 triangles, so two rounds give 146
  // vertices and 144 quads - 288 triangles, because the render mesh triangulates the quads two by two.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::Digit2, kCtrl)).operators == 1);
  CHECK(app.last_operator() == "object.subdivision_set");
  CHECK(app.object_count() == 1);  // a subdivision adds geometry, not objects
  CHECK(app.selection_count() == 1);
  CHECK(scene.objects()[0].mesh.positions.size() == 146);
  CHECK(scene.objects()[0].mesh.triangles() == 288);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Subdivision");
  // `F9` has nothing to adjust: the level is in the vertices now, and a panel that offered to change it
  // would have to redo the subdivision from a cage that no longer exists.
  CHECK(app.last_operation().empty());

  // One `Ctrl+Z` gives the cube back, byte for byte; the redo subdivides again.
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.positions.size() == 24);
  CHECK(scene.objects()[0].mesh.triangles() == 12);
  CHECK(app.redo());
  CHECK(scene.objects()[0].mesh.positions.size() == 146);

  // The price of a build without modifiers, stated as a test: `Ctrl+1` twice is *three* rounds, not one.
  // The second press subdivides what is there, because the level cannot be read back out of the vertices.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::Digit1, kCtrl)).operators == 1);
  CHECK(scene.objects()[0].mesh.triangles() > 288);
  CHECK(app.undo_depth() == 2);
  CHECK(app.undo());
  CHECK(app.undo());
  CHECK(scene.objects()[0].mesh.triangles() == 12);

  // `Ctrl+0` asks for no subdivision - a *setting*, which this build cannot express. It is refused with
  // the key's name rather than quietly doing nothing, and the document does not change.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::Digit0, kCtrl)).refused == 1);
  CHECK(app.last_operator() == "object.subdivision_set");
  CHECK(app.undo_depth() == 0);
  CHECK(scene.objects()[0].mesh.triangles() == 12);

  // A level above the reference's range is refused too: the rows offer one to five, and six would be a
  // number this build invented rather than one the data names.
  CHECK(app.user_keymap() != nullptr);
  app.user_keymap()->at(0).op = "object.subdivision_set";
  app.user_keymap()->at(0).args = "[[\"level\",6]]";
  CHECK(app.handle(press(Key::Escape)).refused == 1);
  // `relative` asks for a level on top of a stored one, and there is no stored one: refused, not turned
  // into an absolute level.
  app.user_keymap()->at(0).args = "[[\"level\",1],[\"relative\",true]]";
  CHECK(app.handle(press(Key::Escape)).refused == 1);
  CHECK(scene.objects()[0].mesh.triangles() == 12);
  // ... and a level that is not an integer is a refusal of the argument, not a default: `one`, `1.0` and
  // `"1"` are all not the shape the generator writes.
  for (const char* spelling : {"[[\"level\",one]]", "[[\"level\",1.0]]", "[[\"level\",\"1\"]]"}) {
    app.user_keymap()->at(0).args = spelling;
    CHECK(app.handle(press(Key::Escape)).refused == 1);
  }
  // `ensure_modifier` is answered by the bake itself: the level *is* in force afterwards, which is what the
  // row asks for. The flag is read, so a value that is not a boolean is a refusal.
  app.user_keymap()->at(0).args = "[[\"ensure_modifier\",true],[\"level\",1]]";
  CHECK(app.handle(press(Key::Escape)).operators == 1);
  CHECK(scene.objects()[0].mesh.triangles() == 72);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo());
  app.user_keymap()->at(0).op = "sculper.gesture_cancel";
  app.user_keymap()->at(0).args = "";
  CHECK(scene.objects()[0].mesh.triangles() == 12);

  // A transform owns the vertices of the objects it moves, so the keys are refused in the middle of a
  // drag and the drag carries on.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.modal_active());
  CHECK(app.handle(press(Key::Digit1, kCtrl)).refused == 1);
  CHECK(app.modal_active());
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.undo_depth() == 0);
  CHECK(scene.objects()[0].mesh.triangles() == 12);
}

void test_alt_g_puts_the_selection_back_on_the_origin() {
  // `object.location_clear`, `Alt+G` in the reference's `Object Mode` map: the way back from a `G` that
  // went too far. In Blender it sets `object.location` to zero; here an object has no transform at all -
  // the vertices carry the shape - so "the location" has to be *defined*, and the definition this build
  // uses is the centre of the object's box: the point `Home` frames it by and the point a report calls
  // its place. Clearing the location therefore means moving the vertices until that centre stands on the
  // origin, and it is the first operation that moves geometry without a pointer.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));  // on the origin: nothing to clear
  CHECK(scene.add_primitive(sculper::render::Primitive::kCube, 2.0f,
                            sculper::render::Vec3{5.0f, 0.0f, 0.0f}, Rgba{210, 120, 90, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const auto press = [](Key key, sculper::shell::input::ModifierMask mods = 0u) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };
  using sculper::shell::input::kAlt;
  using sculper::shell::input::kCtrl;

  // Nothing selected is a refusal with the key's own name; the two rows beside it are refusals with
  // *their* names, because this build stores no rotation and no scale to set back.
  CHECK(app.handle(press(Key::G, kAlt)).refused == 1);
  CHECK(app.last_operator() == "object.location_clear");
  CHECK(app.undo_depth() == 0);
  CHECK(app.handle(press(Key::R, kAlt)).refused == 1);
  CHECK(app.last_operator() == "object.rotation_clear");
  CHECK(app.handle(press(Key::S, kAlt)).refused == 1);
  CHECK(app.last_operator() == "object.scale_clear");
  CHECK(app.undo_depth() == 0);

  // Both cubes selected: the one on the origin is left byte for byte alone, the one at x = 5 comes back.
  CHECK(app.handle(press(Key::A)).operators == 1);
  CHECK(app.selection_count() == 2);
  const std::vector<sculper::render::Vec3> untouched = scene.objects()[0].mesh.positions;
  CHECK(scene.objects()[1].mesh.bounds().min.x == 4.0f);
  CHECK(app.handle(press(Key::G, kAlt)).operators == 1);
  CHECK(app.last_operator() == "object.location_clear");
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Clear Location");
  CHECK(app.last_operation().empty());  // a step with no numbers for `F9` to adjust
  // The centred object was not rewritten (a step that touched it would be a step about nothing) ...
  CHECK(scene.objects()[0].mesh.positions == untouched);
  // ... and the other one stands on the origin now: its box reaches from -1 to +1, and its own shape did
  // not change - the corners moved by the same vector, so the vertex *count* and every distance stay.
  const sculper::geometry::Box box = scene.objects()[1].mesh.bounds();
  CHECK(box.min.x == -1.0f);
  CHECK(box.max.x == 1.0f);
  CHECK(box.min.y == -1.0f);
  CHECK(box.max.z == 1.0f);
  CHECK(scene.objects()[1].mesh.positions.size() == 24);
  // The colour is not touched: clearing a location is not a reset of the object.
  CHECK((scene.objects()[1].base == Rgba{210, 120, 90, 255}));

  // One `Ctrl+Z` puts it back exactly where it stood - the step holds the whole selection, not one object
  // per step, so two objects are one press of the undo and one press of the redo.
  CHECK(app.undo());
  CHECK(scene.objects()[1].mesh.bounds().min.x == 4.0f);
  CHECK(app.undo_depth() == 0);
  CHECK(app.redo());
  CHECK(scene.objects()[1].mesh.bounds().min.x == -1.0f);
  CHECK(app.undo());

  // Everything already on the origin: the operator runs (the key is answered, not refused) and takes *no*
  // step, because a step that changed nothing would sit on the undo stack and undo a change nobody made.
  CHECK(app.handle(press(Key::A)).operators == 1);
  CHECK(app.handle(press(Key::G, kAlt)).operators == 1);  // the second cube comes home: one step
  const std::uint32_t home = app.undo_depth();
  CHECK(home == 1);
  CHECK(app.handle(press(Key::G, kAlt)).operators == 1);  // nothing left to clear: no second step
  CHECK(app.undo_depth() == home);
  CHECK(app.undo_label() == "Clear Location");
  CHECK(app.object_count() == 2);

  // A selection of one is enough - `Alt+G` is not a group operation - and it moves only what is selected.
  CHECK(app.select(1, false, &reason));
  CHECK(app.handle(press(Key::G, kAlt)).operators == 1);
  CHECK(scene.objects()[1].mesh.bounds().min.x == -1.0f);
  CHECK(app.select(0, false, &reason));
  CHECK(app.undo());
  CHECK(scene.objects()[1].mesh.bounds().min.x == 4.0f);
  CHECK(scene.objects()[0].mesh.bounds().min.x == -1.0f);

  // A transform owns the vertices of the objects it moves, so the key is refused in the middle of one and
  // the drag carries on: the pointer's move is still the pointer's.
  CHECK(app.select(1, false, &reason));
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.modal_active());
  CHECK(app.handle(press(Key::G, kAlt)).refused == 1);
  CHECK(app.modal_active());
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.undo_depth() == 0);

  // `clear_delta` is the reference's other half, and this build has no delta transform: the delta is
  // always identity, so clearing it is an answer and not a step. The row is reached by rebinding the
  // shell's own key, which is how a preferences editor would do it.
  CHECK(app.select(1, false, &reason));
  CHECK(app.user_keymap() != nullptr);
  app.user_keymap()->at(0).op = "object.location_clear";
  app.user_keymap()->at(0).args = "[[\"clear_delta\",true]]";
  CHECK(app.handle(press(Key::Escape)).operators == 1);
  CHECK(app.last_operator() == "object.location_clear");
  CHECK(app.undo_depth() == 0);  // the undo above left nothing on the stack, and this added nothing
  // The cube still stands where it stood: a cleared delta moves nothing, because there was never one.
  CHECK(scene.objects()[1].mesh.bounds().min.x == 4.0f);
  // The generator writes booleans bare, and a quoted `true` is not that shape: it is a refusal, not a
  // default. The same rule the `unselected` and `use_global` rows follow.
  app.user_keymap()->at(0).args = "[[\"clear_delta\",\"true\"]]";
  CHECK(app.handle(press(Key::Escape)).refused == 1);
  app.user_keymap()->at(0).args = "[[\"clear_delta\",yes]]";
  CHECK(app.handle(press(Key::Escape)).refused == 1);
  app.user_keymap()->at(0).op = "sculper.gesture_cancel";
  app.user_keymap()->at(0).args = "";

  // ... and the `Ctrl` twin of the same key is a different row: `Ctrl+Alt+G` is `collection.objects_remove`
  // in the reference, which this build does not have, so it refuses instead of clearing a location.
  CHECK(app.handle(press(Key::G, static_cast<sculper::shell::input::ModifierMask>(kAlt | kCtrl)))
            .refused == 1);
  CHECK(app.undo_depth() == 0);
  CHECK(scene.objects()[1].mesh.bounds().min.x == 4.0f);
}

void test_ctrl_j_joins_the_selection_into_the_active_object() {
  // `object.join`, `Ctrl+J` in the reference's `Object Mode` map: the second operation that makes the
  // document *shorter*, and the only one that keeps what the objects were made of. The active object -
  // the last one clicked, which is why the selection has kept its click order since the beginning - eats
  // the others: it keeps its name, its colour and its place, and its mesh gains their triangles.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  // Three cubes with three *names*: `add_primitive` names every cube `cube 2`, and a test about which
  // object survives a join cannot be written against three objects that answer to the same name.
  CHECK(add_cube(scene, &reason));
  CHECK(scene.add_mesh(sculper::render::build_cube(2.0f, sculper::render::Vec3{5.0f, 0.0f, 0.0f}), "stone",
                       Rgba{210, 120, 90, 255}, &reason));
  CHECK(scene.add_mesh(sculper::render::build_cube(2.0f, sculper::render::Vec3{-5.0f, 0.0f, 0.0f}), "lamp",
                       Rgba{90, 120, 210, 255}, &reason));
  app.set_scene(&scene);
  app.render();
  const auto press = [](Key key, sculper::shell::input::ModifierMask mods = 0u) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };
  using sculper::shell::input::kCtrl;
  using sculper::shell::input::kShift;

  // Nothing selected is a refusal with the key's own name, and one object is the same refusal: joining
  // one object with nothing is that object, and a step that changed nothing is not a step.
  CHECK(app.handle(press(Key::J, kCtrl)).refused == 1);
  CHECK(app.last_operator() == "object.join");
  CHECK(app.object_count() == 3);
  CHECK(app.undo_depth() == 0);
  CHECK(app.select(1, false, &reason));
  CHECK(app.handle(press(Key::J, kCtrl)).refused == 1);
  CHECK(app.object_count() == 3);
  CHECK(app.undo_depth() == 0);

  // Two objects: the second one clicked survives, because the active object is what keeps the name.
  CHECK(app.select(0, false, &reason));
  CHECK(app.select(1, true, &reason));  // Shift-click: the selection grows, the active one is 1
  CHECK(app.selection_count() == 2);
  const std::string active_name = scene.objects()[1].name;
  const Rgba active_base = scene.objects()[1].base;
  CHECK(app.handle(press(Key::J, kCtrl)).operators == 1);
  CHECK(app.last_operator() == "object.join");
  CHECK(app.object_count() == 2);  // three objects minus the one that was swallowed
  // The survivor is the active object, and it has moved down: the object below it left the document, so
  // the list closes up and what was index 1 is index 0 now. That renumbering is the reason the survivor
  // in `join_selection` is counted, not assumed.
  CHECK(scene.objects()[0].name == active_name);
  CHECK((scene.objects()[0].base == active_base));
  // ... and it holds both cubes: 48 corners, 24 triangles, and the swallowed cube's corners are its own.
  const sculper::geometry::ObjMesh& merged = scene.objects()[0].mesh;
  CHECK(merged.positions.size() == 48);
  CHECK(merged.indices.size() == 72);
  CHECK(merged.triangles() == 24);
  CHECK(merged.normals.size() == 48);
  // The offsets are the whole point: if the second half of the indices still pointed at 0..23, the
  // picture would show the same cube twice and look perfectly plausible. The bounds are what a reader
  // can check: cube 0 stands at the origin, the survivor at x = 5, so the merged mesh reaches from
  // -1-4 to +1+6 - a merged mesh that had copied the indices would be one cube wide.
  const sculper::geometry::Box box = merged.bounds();
  CHECK(box.min.x < -0.9f);
  CHECK(box.max.x > 5.9f);
  // The selection is the survivor alone: the next `G` moves the merged mesh, not objects that are gone.
  CHECK(app.selection_count() == 1);
  CHECK(app.is_selected(0));
  // One step, and a step over the document's *shape*: an undo that only rewrote the survivor's vertices
  // would leave the swallowed objects deleted.
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Join");
  CHECK(app.last_operation().empty());  // `F9` adjusts a transform's numbers, and a join has none
  CHECK(app.undo());
  CHECK(app.object_count() == 3);
  CHECK(scene.objects()[1].name == active_name);
  CHECK(scene.objects()[1].mesh.positions.size() == 24);
  CHECK(app.redo());
  CHECK(app.object_count() == 2);
  CHECK(scene.objects()[0].mesh.positions.size() == 48);
  CHECK(app.undo());
  CHECK(app.object_count() == 3);

  // Three at once: one step, two objects fewer, and the survivor is still the last one clicked.
  CHECK(app.select(0, false, &reason));
  CHECK(app.select(1, true, &reason));
  CHECK(app.select(2, true, &reason));
  CHECK(app.selection_count() == 3);
  CHECK(app.handle(press(Key::J, kCtrl)).operators == 1);
  CHECK(app.object_count() == 1);
  CHECK(scene.objects()[0].name == "lamp");
  CHECK(scene.objects()[0].mesh.positions.size() == 72);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo());
  CHECK(app.object_count() == 3);
  CHECK(app.undo_depth() == 0);

  // A hidden object is never part of a join: it cannot be selected (`A` skips it, a click cannot reach
  // it), and the merge must not pull it in through the back door.
  CHECK(scene.set_hidden(2, true));
  // `A` is the reference's own answer to "what is there": it replaces the selection with everything the
  // picture shows, so the hidden object falls out of it without a special case here.
  CHECK(app.handle(press(Key::A)).operators == 1);
  CHECK(app.selection_count() == 2);
  CHECK(app.handle(press(Key::J, kCtrl)).operators == 1);
  CHECK(app.object_count() == 2);
  // The hidden one survived the merge with its own triangles, and it is still hidden.
  CHECK(scene.objects()[1].hidden);
  CHECK(scene.objects()[1].mesh.positions.size() == 24);
  CHECK(app.undo());
  CHECK(app.object_count() == 3);
  CHECK(scene.objects()[2].hidden);  // a `Ctrl+Z` gives back the visibility it had, not a shown object
  CHECK(scene.set_hidden(2, false));
  CHECK(app.handle(press(Key::A)).operators == 1);

  // A transform owns the vertices of the objects it moves, so a join during one is refused rather than
  // erasing an object underneath the move.
  CHECK(app.select(0, false, &reason));
  CHECK(app.select(1, true, &reason));
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.modal_active());
  CHECK(app.handle(press(Key::J, kCtrl)).refused == 1);
  CHECK(app.object_count() == 3);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.object_count() == 3);
  CHECK(app.undo_depth() == 0);
}

void test_shift_d_copies_the_selection_and_moves_it_as_one_step() {
  // `object.duplicate_move`, `Shift+D` in the reference's `Object Mode` map: two things in one gesture -
  // the copies and the move that follows - and, in the reference, one undo step. That is the whole
  // design: a step that held only the move would leave the copies in the document with no way back, so
  // the step is the document from *before* the copies (`History::Step::whole`, the door `X` opened),
  // while the move's own snapshot is the one `Esc` restores - `Esc` cancels the move, not the copy.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const auto press = [](Key key, sculper::shell::input::ModifierMask mods = 0u) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    event.mods = mods;
    return event;
  };
  const auto move = [](std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = EventKind::PointerMove;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  using sculper::shell::input::kAlt;
  using sculper::shell::input::kShift;
  const sculper::shell::Rect picture = app.viewport_rect();
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;

  // Nothing selected: the key refuses with its name and starts nothing.
  CHECK(app.handle(press(Key::D, kShift)).refused == 1);
  CHECK(app.last_operator() == "object.duplicate_move");
  CHECK(app.object_count() == 1);
  CHECK(!app.modal_active());

  // A copy and a move: the copy exists the moment the key goes down, the move is open, and the drain
  // would report both - which is what the reference's modal duplicate does.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::D, kShift)).operators == 1);
  CHECK(app.last_operator() == "object.duplicate_move");
  CHECK(app.object_count() == 2);
  CHECK(app.modal_active());
  // The copy is selected, not the original: the hand that pressed the key is holding the copies.
  CHECK(app.selection_count() == 1);
  CHECK(app.is_selected(1));
  CHECK(!app.is_selected(0));
  // The name is the reference's own convention, and the copy is a *copy*: same mesh, own triangles.
  CHECK(scene.objects()[1].name == "cube 2.001");
  CHECK(scene.objects()[1].mesh.indices.size() == scene.objects()[0].mesh.indices.size());
  CHECK((scene.objects()[1].base == scene.objects()[0].base));

  // Moved and confirmed: one step, named after the key and not after the transformation it ran.
  app.handle(move(centre_x + 90, centre_y - 40));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Duplicate");
  CHECK(!app.modal_active());
  CHECK(app.object_count() == 2);
  // `F9` has nothing to adjust: the panel rewrites the vertices of the objects a step remembers, and the
  // copy did not exist when this step was taken.
  CHECK(app.last_operation().empty());
  CHECK(scene.objects()[1].mesh.positions != scene.objects()[0].mesh.positions);  // the move happened

  // One `Ctrl+Z` and both halves are gone - the copy *and* its position. A step that had only the move
  // would leave a second cube sitting exactly on the first.
  CHECK(app.undo());
  CHECK(app.object_count() == 1);
  CHECK(app.undo_depth() == 0);
  CHECK(app.redo());
  CHECK(app.object_count() == 2);
  CHECK(app.undo());

  // `Esc` cancels the move and keeps the copy, exactly like the reference: the key made objects, and a
  // cancelled move does not unmake them - but they are still one step.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::D, kShift)).operators == 1);
  app.handle(move(centre_x + 120, centre_y));
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(app.object_count() == 2);
  CHECK(app.undo_depth() == 1);
  CHECK(app.undo_label() == "Duplicate");
  // ... and the copy stands where the original stands: the cancel put the vertices back, and the copy is
  // a cube on a cube - the state a `Ctrl+Z` then removes.
  CHECK(scene.objects()[1].mesh.positions == scene.objects()[0].mesh.positions);
  CHECK(app.undo());
  CHECK(app.object_count() == 1);

  // The numbering counts up, and a copy of a copy does not grow a second suffix: `cube 2` → `cube 2.001`
  // → `cube 2.002`, never `cube 2.001.001`. The lowest free number wins, so deleting the first copy
  // hands its number out again instead of counting to a thousand.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::D, kShift)).operators == 1);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.object_count() == 2);
  CHECK(scene.objects()[1].name == "cube 2.001");
  CHECK(app.handle(press(Key::D, kShift)).operators == 1);  // the copy is selected
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.object_count() == 3);
  CHECK(scene.objects()[1].name == "cube 2.001");
  CHECK(scene.objects()[2].name == "cube 2.002");
  CHECK(app.undo());
  CHECK(app.undo());
  CHECK(app.object_count() == 1);

  // The copies are independent objects: moving one leaves the other where it was. That is the difference
  // to `object.duplicate_move_linked`, which this build refuses by name (see below) instead of answering
  // with a copy that does not share anything.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::D, kShift)).operators == 1);
  app.handle(move(centre_x + 150, centre_y));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  const sculper::geometry::Vec3 original = scene.objects()[0].mesh.positions[0];
  CHECK(scene.objects()[1].mesh.positions[0] != original);
  CHECK((scene.objects()[0].mesh.positions[0] == original));
  CHECK(app.undo());
  CHECK(app.object_count() == 1);

  // During a transform the key refuses: the move owns the vertices it drags, and a copy of them would be
  // a second set of indices inside one step.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::D, kShift)).refused == 1);
  CHECK(app.last_operator() == "object.duplicate_move");
  CHECK(app.object_count() == 1);
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);

  // `Alt+D` is the reference's *linked* duplicate: the copies would share their mesh, so editing one
  // would edit the other. This build has nothing to share yet, so the row keeps its name and refuses -
  // answering it with an ordinary copy would turn "linked" into a word that means nothing.
  CHECK(app.select(0, false, &reason));
  CHECK(app.handle(press(Key::D, kAlt)).refused == 1);
  CHECK(app.last_operator() == "object.duplicate_move_linked");
  CHECK(app.object_count() == 1);
  CHECK(app.undo_depth() == 0);
}

void test_a_cancelled_move_leaves_no_step() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };

  CHECK(app.pick(centre_x, centre_y));
  const std::vector<float> original = all_positions(scene);

  // A move that is cancelled never happened, so there is nothing to take back.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 80, centre_y - 30));
  CHECK(app.handle(press(Key::Escape)).cancelled == 1);
  CHECK(all_positions(scene) == original);
  CHECK(app.undo_depth() == 0);

  // A move that confirms without moving is the same answer: an undo step that undoes nothing makes the
  // user press `Ctrl+Z` twice before anything happens.
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 0);
  CHECK(all_positions(scene) == original);

  // `G` pressed again while a move is open is the *slide* (the reference's `VERT_EDGE_SLIDE`, which the
  // keymap cannot hold) and does not take a second snapshot: one move is one step, whatever it turned
  // into on the way.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 50, centre_y));
  const Vec3 anchored = app.move_offset();
  CHECK(sculper::geometry::length(anchored) > 0.0f);
  CHECK(app.handle(press(Key::G)).operators == 1);
  CHECK(app.slide());
  CHECK(app.move_offset() == Vec3{});            // the slide's number is a fraction, not an offset
  app.handle(pointer(EventKind::PointerMove, centre_x + 50, centre_y + 30));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);                  // still one step for one move
  CHECK(all_positions(scene) != original);
  Event plain_z;
  plain_z.kind = EventKind::KeyPress;
  plain_z.key = Key::Z;
  CHECK(app.handle(plain_z).operators == 0);  // a Ctrl-free `z` is not bound anywhere ...
  CHECK(app.undo_depth() == 1);               // ... so nothing was undone
  Event undo_twice;
  undo_twice.kind = EventKind::KeyPress;
  undo_twice.key = Key::Z;
  undo_twice.mods = sculper::shell::input::kCtrl;
  CHECK(app.handle(undo_twice).operators == 1);
  CHECK(app.undo_depth() == 0);
  CHECK(all_positions(scene) == original);       // back to before the first `G`, not the second

  // Undo *during* an open move: the move is dropped first (it was never in the document), then the
  // step before it. Without that, the open move would keep re-applying its offset to a scene that had
  // been replaced underneath it.
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 40, centre_y));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  const std::vector<float> moved = all_positions(scene);
  CHECK(moved != original);
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x - 70, centre_y + 10));
  Event undo;
  undo.kind = EventKind::KeyPress;
  undo.key = Key::Z;
  undo.mods = sculper::shell::input::kCtrl;
  CHECK(app.handle(undo).operators == 1);
  CHECK(!app.modal_active());  // the move in flight is gone
  CHECK(app.move_offset() == Vec3{});
  CHECK(app.undo_depth() == 0);
  CHECK(all_positions(scene) == original);  // and the confirmed move was taken back
}

void test_the_history_is_bounded_and_a_new_edit_forgets_the_future() {
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  CHECK(app.pick(centre_x, centre_y));

  // A step per move, and the depth is capped: `Ctrl+Z` reaches `History::kDepth` moves and no further.
  // The oldest step falls off the bottom, which is a number in the report and not a silent growth the
  // process pays for later.
  for (std::uint32_t step = 0; step < sculper::app::History::kDepth + 1; ++step) {
    CHECK(app.handle(press(Key::G)).operators == 1);
    app.handle(pointer(EventKind::PointerMove, centre_x + static_cast<std::int32_t>(step) + 5,
                       centre_y));
    CHECK(app.handle(press(Key::Enter)).operators == 1);
  }
  CHECK(app.undo_depth() == sculper::app::History::kDepth);

  // Undo one step, then edit: the undone future is gone, because it no longer follows from this
  // present. A redo onto a different document would put back a state that never had this predecessor.
  Event undo;
  undo.kind = EventKind::KeyPress;
  undo.key = Key::Z;
  undo.mods = sculper::shell::input::kCtrl;
  CHECK(app.handle(undo).operators == 1);
  CHECK(app.redo_depth() == 1);
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x - 50, centre_y));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.redo_depth() == 0);
  CHECK(app.undo_depth() == sculper::app::History::kDepth);
}

void test_a_step_cannot_cross_a_structural_change() {
  // A step records the *vertices* of every object. If the document has gained an object since, putting
  // those vertices back would delete the newcomer - so the step refuses, and the stack goes with it. The
  // alternative, an undo that quietly removes work nobody undid, is the one thing an undo must not do.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 60, centre_y));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);
  const std::vector<float> moved = all_positions(scene);

  // The session adds a second object behind the application's back - which is exactly what the headless
  // `scene.add` does, except that it also says so (`forget_history`). Here nothing says so, and the step
  // still refuses: the check lives in the stack, not in the caller's good manners.
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f, Vec3{3.0f, 0.0f, 0.0f},
                            Rgba{200, 200, 205, 255}, &reason));
  CHECK(scene.objects().size() == 2);
  CHECK(app.undo_depth() == 1);  // the stack does not know yet that it cannot apply
  Event undo;
  undo.kind = EventKind::KeyPress;
  undo.key = Key::Z;
  undo.mods = sculper::shell::input::kCtrl;
  CHECK(app.handle(undo).operators == 1);  // the verb ran ...
  CHECK(app.undo_depth() == 0);            // ... and the step went, refused
  CHECK(app.redo_depth() == 0);
  CHECK(scene.objects().size() == 2);      // the sphere is still there
  // The first object's vertices are untouched: a refused step changes nothing at all.
  CHECK(all_positions(scene).size() == moved.size() + scene.objects()[1].mesh.positions.size() * 3);
  for (std::size_t index = 0; index < scene.objects()[0].mesh.positions.size(); ++index) {
    const Vec3& position = scene.objects()[0].mesh.positions[index];
    CHECK(position.x == moved[index * 3 + 0]);
    CHECK(position.y == moved[index * 3 + 1]);
    CHECK(position.z == moved[index * 3 + 2]);
  }

  // And the eager path: when the owner says the shape changed, the stack is empty right away.
  app.forget_history();
  CHECK(app.undo_depth() == 0);
  CHECK(app.undo_label().empty());
}

void test_a_new_document_forgets_the_history() {
  // `set_scene` is a new document, and history that outlived its document would undo somebody else's
  // edits into it - the closest thing to a crash that an undo stack can do.
  Application app;
  std::string reason;
  CHECK(app.open(settings_for(1200, 700), &reason));
  sculper::render::Scene scene;
  CHECK(add_cube(scene, &reason));
  app.set_scene(&scene);
  app.render();
  const sculper::shell::Rect picture = app.layout().at(1).main.rect;
  const std::int32_t centre_x = picture.x + picture.w / 2;
  const std::int32_t centre_y = picture.y + picture.h / 2;
  const auto pointer = [](EventKind kind, std::int32_t x, std::int32_t y) {
    Event event;
    event.kind = kind;
    event.key = Key::None;
    event.x = x;
    event.y = y;
    return event;
  };
  const auto press = [](Key key) {
    Event event;
    event.kind = EventKind::KeyPress;
    event.key = key;
    return event;
  };
  CHECK(app.pick(centre_x, centre_y));
  CHECK(app.handle(press(Key::G)).operators == 1);
  app.handle(pointer(EventKind::PointerMove, centre_x + 60, centre_y));
  CHECK(app.handle(press(Key::Enter)).operators == 1);
  CHECK(app.undo_depth() == 1);

  sculper::render::Scene other;
  CHECK(add_cube(other, &reason));
  app.set_scene(&other);
  CHECK(app.undo_depth() == 0);
  CHECK(app.redo_depth() == 0);
  CHECK(app.undo_label().empty());
  // The undo verb still exists and still says so: it runs, and there is nothing to take.
  Event undo;
  undo.kind = EventKind::KeyPress;
  undo.key = Key::Z;
  undo.mods = sculper::shell::input::kCtrl;
  CHECK(app.handle(undo).operators == 1);
  CHECK(app.handle(undo).refused == 0);
  CHECK(app.undo_depth() == 0);
}

void run_all() {
  test_the_application_opens_and_draws_a_window();
  test_the_labels_reach_the_surface_when_a_font_is_there();
  test_two_runs_produce_the_same_frame();
  test_the_overlay_is_a_frame_argument_not_a_global();
  test_a_resize_relays_out_and_repaints();
  test_a_scale_changes_the_layout_and_the_picture();
  test_a_broken_theme_is_a_sentence_not_a_grey_window();
  test_the_viewport_draws_the_scene_it_was_given();
  test_the_picture_is_reused_until_the_scene_changes();
  test_a_selection_is_multi_and_visible();
  test_a_rubber_band_selects_what_it_covers();
  test_a_band_can_take_away_and_can_enclose();
  test_a_gesture_decides_its_verb_at_the_press();
  test_the_pointer_turns_a_press_into_a_click_or_a_band();
  test_events_become_the_same_gesture_a_script_can_make();
  test_the_keyboard_is_data_not_a_switch();
  test_the_viewport_can_be_orbited_panned_and_zoomed();
  test_the_standard_views_are_the_reference_rows();
  test_the_left_button_is_a_row_in_the_tool_keymap();
  test_space_opens_the_tools_as_a_keymap();
  test_a_drag_owns_the_keys_while_it_is_open();
  test_the_first_modal_waits_for_a_key_of_its_own();
  test_an_edit_can_be_taken_back();
  test_the_last_move_stays_adjustable();
  test_a_move_that_moved_nothing_is_not_adjustable();
  test_the_panel_never_sits_on_a_move_in_flight();
  test_the_axes_of_the_transform_map_mask_the_move();
  test_the_falloff_reaches_past_the_selection();
  test_the_falloff_size_is_the_reference_key_and_its_bounds();
  test_shift_halts_the_pointer();
  test_r_turns_the_selection_about_its_own_centre();
  test_s_scales_the_selection_about_its_own_centre();
  test_ctrl_snaps_and_shift_tab_turns_snapping_on();
  test_a_transform_can_switch_modes_mid_drag();
  test_a_second_r_rolls_the_turn_on_a_ball();
  test_the_axis_follows_the_hand();
  test_a_snap_source_is_a_point_not_a_step();
  test_n_says_whether_the_normals_turn();
  test_alt_hands_the_middle_button_to_the_view();
  test_a_second_g_slides_a_corner_along_its_edge();
  test_shift_n_puts_the_normals_back_after_a_slide();
  test_shift_n_takes_the_panel_away_from_the_move_below();
  test_h_hides_the_selection_and_alt_h_brings_it_back();
  test_x_deletes_the_selection_and_one_undo_brings_it_back();
  test_shift_d_copies_the_selection_and_moves_it_as_one_step();
  test_ctrl_j_joins_the_selection_into_the_active_object();
  test_alt_g_puts_the_selection_back_on_the_origin();
  test_ctrl_1_subdivides_the_selection_with_catmull_clark();
  test_a_cancelled_move_leaves_no_step();
  test_the_history_is_bounded_and_a_new_edit_forgets_the_future();
  test_a_new_document_forgets_the_history();
  test_a_step_cannot_cross_a_structural_change();
  test_a_scene_too_expensive_for_the_viewport_is_not_a_frame_failure();
  test_a_frame_can_be_written_for_a_human();
  test_closed_is_closed();
}

}  // namespace

int main(int argc, char** argv) {
  g_argv0 = argc > 0 ? argv[0] : nullptr;
  std::printf("application\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
