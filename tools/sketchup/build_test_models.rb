# Builds the test models in tests/models/ with SketchUp itself, and writes a
# picture of every saved scene for tests/reference/.
#
# Run one model per SketchUp start (see tools/sketchup/README.md):
#   set UE_MODEL=nested_levels
#   set UE_OUT=<folder for the .skp>
#   set UE_PICS=<folder for the .png pictures>
#   SketchUp.exe -RubyStartup tools/sketchup/build_test_models.rb
#
# Everything in the models is made here. Lengths are in inches, as in SketchUp.

MODEL = ENV['UE_MODEL'] || 'nested_levels'
OUT = ENV['UE_OUT'] || Dir.pwd
PICS = ENV['UE_PICS'] || OUT
GARDEN = ENV['UE_GARDEN'] || ''

def log(text)
  File.open(File.join(OUT, "build_#{MODEL}.log"), 'a') { |f| f.puts "#{Time.now} #{text}" }
end

# ---- small helpers -------------------------------------------------------

def colour(model, name, rgb)
  mat = model.materials.add(name)
  mat.color = Sketchup::Color.new(*rgb)
  mat
end

# A box from (x, y, z), w wide (X), d deep (Y), h high (Z), faces pointing out.
def box(ents, x, y, z, w, d, h, mat = nil)
  before = ents.grep(Sketchup::Face)
  face = ents.add_face([x, y, z], [x + w, y, z], [x + w, y + d, z], [x, y + d, z])
  face.reverse! if face.normal.z > 0
  face.pushpull(-h)
  made = ents.grep(Sketchup::Face) - before
  made.each { |f| f.material = mat } if mat
  made
end

def tr(x, y, z)
  Geom::Transformation.translation([x, y, z])
end

def rot_z(deg)
  Geom::Transformation.rotation(ORIGIN, Z_AXIS, deg.degrees)
end

def scale(sx, sy, sz)
  Geom::Transformation.scaling(ORIGIN, sx, sy, sz)
end

def place(ents, defn, t, name)
  inst = ents.add_instance(defn, t)
  inst.name = name
  inst
end

# A saved scene looking at the whole model from a direction, framed for a
# 1280 x 720 picture. The framing is worked out from the model's bounds, not
# with zoom_extents, so it does not depend on the shape of SketchUp's window.
ASPECT = 1280.0 / 720.0
FOV = 35.0 # vertical, degrees

def scene(model, name, direction, perspective: true, up: [0, 0, 1])
  b = model.bounds
  centre = b.center
  back = Geom::Vector3d.new(*direction).normalize # from the target to the eye
  right = (back * Geom::Vector3d.new(*up)).normalize
  right.reverse!
  top = (right * back).normalize
  top.reverse!
  corners = (0..7).map { |i| b.corner(i) }
  half_h = Math.tan(FOV.degrees / 2)
  half_w = half_h * ASPECT
  margin = 1.1
  if perspective
    # Distance at which every corner is inside the picture.
    dist = corners.map do |c|
      v = c - centre
      x = v.dot(right).abs * margin
      y = v.dot(top).abs * margin
      z = v.dot(back)
      [x / half_w, y / half_h].max + z
    end.max
  else
    dist = 5000
  end
  eye = centre.offset(back, dist)
  cam = Sketchup::Camera.new(eye, centre, top)
  cam.perspective = perspective
  if perspective
    cam.fov = FOV
  else
    w = corners.map { |c| (c - centre).dot(right).abs }.max * 2 * margin
    h = corners.map { |c| (c - centre).dot(top).abs }.max * 2 * margin
    cam.height = [h, w / ASPECT].max
  end
  model.active_view.camera = cam
  model.pages.add(name)
end

# ---- the models ----------------------------------------------------------

# Components nested three levels deep: Floor > Room > Desk, Chair and a Rug group.
def nested_levels(m)
  concrete = colour(m, 'Concrete', [170, 170, 165])
  timber = colour(m, 'Timber', [150, 105, 60])
  fabric = colour(m, 'Fabric', [60, 130, 90])
  steel = colour(m, 'Steel', [70, 75, 85])
  rug_red = colour(m, 'Rug red', [170, 50, 50])

  chair = m.definitions.add('Chair')
  box(chair.entities, 0, 0, 0, 18, 18, 18, fabric)
  box(chair.entities, 0, 16, 18, 18, 2, 16, fabric)

  desk = m.definitions.add('Desk')
  box(desk.entities, 0, 0, 0, 48, 24, 30, timber)

  room = m.definitions.add('Room')
  box(room.entities, 0, 0, 0, 120, 96, 4, concrete)
  place(room.entities, desk, tr(12, 60, 4), 'Desk')
  place(room.entities, chair, tr(24, 40, 4), 'Chair left')
  place(room.entities, chair, tr(66, 40, 4) * rot_z(90), 'Chair turned')
  rug = room.entities.add_group
  rug.name = 'Rug'
  box(rug.entities, 0, 0, 0, 40, 30, 0.5, rug_red)
  rug.transformation = tr(70, 10, 4)

  floor = m.definitions.add('Floor')
  place(floor.entities, room, tr(0, 0, 0), 'Room west')
  place(floor.entities, room, tr(252, 96, 0) * rot_z(180), 'Room east')
  box(floor.entities, 124, 40, 0, 4, 16, 120, steel)

  place(m.entities, floor, tr(0, 0, 0), 'Ground floor')
  place(m.entities, floor, tr(0, 0, 130), 'Upper floor')
  # Loose geometry in the model itself, not in any component.
  site = m.entities.add_face([-24, -24, -1], [276, -24, -1], [276, 120, -1], [-24, 120, -1])
  site.reverse! if site.normal.z < 0
  site.material = concrete

  scene(m, 'Overview', [-1, -1.6, 1.1])
  scene(m, 'Top', [0, 0, 1], perspective: false, up: [0, 1, 0])
end

# Placements that mirror or stretch one asymmetric component.
def mirrored_scaled(m)
  white = colour(m, 'Sand', [215, 195, 150])
  marker = colour(m, 'Marker red', [200, 40, 40])

  flag = m.definitions.add('L block')
  ents = flag.entities
  face = ents.add_face([0, 0, 0], [30, 0, 0], [30, 8, 0], [8, 8, 0], [8, 24, 0], [0, 24, 0])
  face.reverse! if face.normal.z > 0
  face.pushpull(-12)
  ents.grep(Sketchup::Face).each do |f|
    f.material = (f.normal.x > 0.99 && f.bounds.min.x > 29) ? marker : white
  end

  place(m.entities, flag, tr(0, 0, 0), 'Original')
  place(m.entities, flag, tr(100, 0, 0) * scale(-1, 1, 1), 'Mirrored X')
  place(m.entities, flag, tr(0, 80, 0) * scale(1, -1, 1), 'Mirrored Y')
  place(m.entities, flag, tr(140, 0, 0) * scale(2, 1, 0.5), 'Scaled 2 1 0.5')
  place(m.entities, flag, tr(260, 40, 0) * rot_z(90) * scale(-1, 1, 1), 'Mirrored and turned')
  place(m.entities, flag, tr(140, 80, 12) * scale(1, 1, -1), 'Upside down')

  group = m.entities.add_group
  group.name = 'Mirrored group'
  box(group.entities, 0, 0, 0, 20, 10, 10, white)
  group.entities.grep(Sketchup::Face).select { |f| f.normal.x > 0.99 }.each { |f| f.material = marker }
  group.transformation = tr(330, 0, 0) * scale(-1, 1, 1)

  pair = m.definitions.add('Pair')
  place(pair.entities, flag, tr(0, 0, 0), 'Inner original')
  place(pair.entities, flag, tr(70, 0, 0) * scale(-1, 1, 1), 'Inner mirrored')
  place(m.entities, pair, tr(0, 120, 0), 'Pair')
  place(m.entities, pair, tr(260, 120, 0) * scale(-1, 1, 1), 'Pair mirrored')

  scene(m, 'Front', [0.3, -1, 0.7])
  scene(m, 'Top', [0, 0, 1], perspective: false, up: [0, 1, 0])
end

# Single faces (no thickness), so both sides can be seen, painted every way.
def two_sided(m)
  red = colour(m, 'Front red', [200, 50, 50])
  blue = colour(m, 'Back blue', [50, 90, 190])
  green = colour(m, 'Both green', [60, 150, 70])
  yellow = colour(m, 'Front yellow', [220, 190, 40])
  purple = colour(m, 'Back purple', [130, 60, 160])

  panels = [
    ['Front red back blue', red, blue],
    ['Same on both sides', green, green],
    ['Front only', yellow, nil],
    ['Back only', nil, purple],
    ['Unpainted', nil, nil],
  ]
  panels.each_with_index do |(name, front, back), i|
    g = m.entities.add_group
    g.name = name
    x = i * 40
    f = g.entities.add_face([x, 0, 0], [x + 30, 0, 0], [x + 30, 0, 30], [x, 0, 30])
    f.reverse! if f.normal.y > 0 # the front looks towards -Y
    f.material = front if front
    f.back_material = back if back
  end

  scene(m, 'Front side', [0.25, -1, 0.3])
  scene(m, 'Back side', [-0.25, 1, 0.3])
end

# Faces with no paint, in the model, in a component and in painted placements.
def unpainted(m)
  orange = colour(m, 'Orange', [230, 130, 40])
  teal = colour(m, 'Teal', [40, 150, 150])
  pink = colour(m, 'Pink', [220, 120, 170])
  slate = colour(m, 'Slate', [90, 100, 110])
  m.rendering_options['FaceFrontColor'] = Sketchup::Color.new(235, 215, 170)
  m.rendering_options['FaceBackColor'] = Sketchup::Color.new(110, 130, 180)
  m.styles.update_selected_style # or the scenes bring back the old colours

  box(m.entities, 0, 0, 0, 24, 24, 24) # loose and unpainted

  crate = m.definitions.add('Crate')
  box(crate.entities, 0, 0, 0, 24, 24, 24)
  place(m.entities, crate, tr(40, 0, 0), 'Crate plain')
  place(m.entities, crate, tr(80, 0, 0), 'Crate orange').material = orange
  place(m.entities, crate, tr(120, 0, 0), 'Crate teal').material = teal

  mixed = m.entities.add_group
  mixed.name = 'Partly painted, group pink'
  faces = box(mixed.entities, 0, 0, 0, 24, 24, 24)
  faces.select { |f| f.normal.z > 0.99 }.each { |f| f.material = slate }
  mixed.transformation = tr(160, 0, 0)
  mixed.material = pink

  sheet = m.entities.add_group
  sheet.name = 'Open sheet'
  s = sheet.entities.add_face([200, 0, 0], [230, 0, 0], [230, 0, 24], [200, 0, 24])
  s.reverse! if s.normal.y > 0

  scene(m, 'Front', [0.3, -1, 0.6])
  scene(m, 'Back', [-0.3, 1, 0.6])
end

# Tags that are on, off, or hidden in one scene; hidden placements and a hidden face.
def hidden_tags(m)
  wood = colour(m, 'Wood', [160, 110, 70])
  leaf = colour(m, 'Leaf', [70, 140, 60])
  stone = colour(m, 'Stone', [150, 150, 145])
  furniture = m.layers.add('Furniture')
  plants = m.layers.add('Plants')
  off = m.layers.add('Switched off')

  crate = m.definitions.add('Crate')
  box(crate.entities, 0, 0, 0, 20, 20, 20, wood)
  plant = m.definitions.add('Plant')
  box(plant.entities, 0, 0, 0, 12, 12, 36, leaf)

  place(m.entities, crate, tr(0, 0, 0), 'Visible crate').layer = furniture
  hidden = place(m.entities, crate, tr(30, 0, 0), 'Hidden crate')
  hidden.layer = furniture
  hidden.hidden = true
  place(m.entities, crate, tr(60, 0, 0), 'Crate on a switched-off tag').layer = off
  place(m.entities, plant, tr(90, 4, 0), 'Plant one').layer = plants
  place(m.entities, plant, tr(110, 4, 0), 'Plant two').layer = plants

  parent_off = m.entities.add_group
  parent_off.name = 'Group on a switched-off tag'
  parent_off.layer = off
  place(parent_off.entities, crate, tr(0, 40, 0), 'Crate inside').layer = furniture

  parent_hidden = m.entities.add_group
  parent_hidden.name = 'Hidden group'
  parent_hidden.hidden = true
  place(parent_hidden.entities, crate, tr(30, 40, 0), 'Crate inside a hidden group')

  wall = m.entities.add_group
  wall.name = 'Wall with a hidden top'
  faces = box(wall.entities, 60, 40, 0, 40, 8, 30, stone)
  faces.select { |f| f.normal.z > 0.99 }.each { |f| f.hidden = true }

  off.visible = false
  scene(m, 'All', [-0.6, -1, 0.8])
  plants.visible = false
  scene(m, 'No plants', [-0.6, -1, 0.8])
  plants.visible = true
  m.pages.selected_page = m.pages[0]
end

# ---- run -----------------------------------------------------------------

def pictures(m, prefix)
  m.options['PageOptions']['ShowTransition'] = false
  m.pages.each do |page|
    m.pages.selected_page = page
    m.active_view.refresh
    file = File.join(PICS, "#{prefix}_#{page.name.downcase.gsub(/[^a-z0-9]+/, '_')}.png")
    ok = m.active_view.write_image(filename: file, width: 1280, height: 720, antialias: true, transparent: false)
    c = m.active_view.camera
    log("picture #{file} #{ok} fov=#{c.fov} fov_is_height=#{c.fov_is_height?} aspect=#{c.aspect_ratio} window=#{m.active_view.vpwidth}x#{m.active_view.vpheight}")
  end
end

def build
  # Build into the model SketchUp was started with (see the README): emptied
  # first. Sketchup.file_new would ask whether to save it.
  m = Sketchup.active_model
  log("new model ready")
  m.entities.clear!
  m.pages.to_a.each { |page| m.pages.erase(page) }
  # The template may bring its own parts (a person figure); keep only ours.
  # Repeat: a nested part is only unused once its parent is gone.
  loop do
    n = m.definitions.size
    m.definitions.purge_unused
    break if m.definitions.size == n
  end
  m.materials.purge_unused
  m.layers.purge_unused
  send(MODEL, m)
  m.pages.selected_page = m.pages[0]
  path = File.join(OUT, "#{MODEL}.skp")
  log("saved #{path} #{m.save(path)}")
  pictures(m, MODEL)
end

# The garden model saved again by SketchUp: once as SketchUp 2017, once in
# the current file format.
def resave_garden
  m = Sketchup.active_model
  unless m && m.path.downcase.include?('garden_studio')
    Sketchup.open_file(GARDEN)
    UI.start_timer(6, false) { run_safely { resave_garden } }
    return false
  end
  # SketchUp 2021 and later share one file format, so the newest copy is a
  # plain save (version nil) by the SketchUp running this script.
  { 'garden_studio_su2017' => Sketchup::Model::VERSION_2017,
    "garden_studio_su#{Sketchup.version.to_i + 2000}" => nil }.each do |name, version|
    path = File.join(OUT, "#{name}.skp")
    ok = version ? m.save_copy(path, version) : m.save_copy(path)
    log("saved #{path} #{ok}")
    pictures(m, name)
  end
  true
end

def run_safely
  finished = yield
  return unless finished
  File.write(File.join(OUT, "done_#{MODEL}.txt"), 'ok')
  Sketchup.active_model.close(true)
  Sketchup.quit
rescue => e
  log("ERROR #{e} #{e.backtrace.first(3)}")
  File.write(File.join(OUT, "done_#{MODEL}.txt"), "error #{e}")
  Sketchup.quit
end

log("loaded, SketchUp #{Sketchup.version}")

UI.start_timer(8, false) do
  log("started")
  run_safely do
    if MODEL == 'garden_resave'
      resave_garden
    else
      build
      true
    end
  end
end
