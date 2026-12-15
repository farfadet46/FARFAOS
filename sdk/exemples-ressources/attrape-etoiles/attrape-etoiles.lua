-- @nom: Attrape les étoiles
-- @id: attrape-etoiles
-- @version: 1.0
-- @auteur: FarfaOS
-- @categorie: jeux
-- @description: Le farfadet attrape les étoiles qui tombent et évite les rochers. Exemple de jeu avec des ressources.
-- @icone: icone.png
-- @ressources: ressources

-- Les images et la liste des niveaux sont rangées dans l'application (dossier « ressources ») :
-- ressource.image("images/fond.png") les lit, où que l'application soit installée.

local L, H = 640, 400
local f = fenetre.ouvrir("Attrape les étoiles", L, H)
f:limites(L, H, false)                       -- taille fixe

-- ---------- ressources ----------
local function img(nom)
  local i, err = ressource.image(nom)
  if not i then error(err) end
  return i
end
local fond     = img("images/fond.png")
local heros    = img("images/farfadet.png")
local etoile   = img("images/etoile.png")
local bleue    = img("images/etoile-bleue.png")
local rocher   = img("images/rocher.png")
local coeur    = img("images/coeur.png")

-- niveaux.txt : « points vitesse apparition rochers nom », une ligne par niveau
local niveaux = {}
for ligne in ressource.lire("niveaux.txt"):gmatch("[^\n]+") do
  if not ligne:match("^%s*#") then
    local p, v, a, r, nom = ligne:match("^%s*(%d+)%s+(%d+)%s+(%d+)%s+(%d+)%s+(.-)%s*$")
    if p then niveaux[#niveaux + 1] = { points = tonumber(p), vitesse = tonumber(v),
                                        apparition = tonumber(a), rochers = tonumber(r), nom = nom } end
  end
end

-- ---------- état du jeu ----------
local x, cible                -- position du farfadet (centre) et position visée
local objets, eclats
local score, vies, niv, etat  -- etat : "titre", "jeu", "fini"
local prochain, avant, annonce
local record = reglage.lire("record", 0)

local function niveau_pour(s)
  local n = 1
  for i, nv in ipairs(niveaux) do if s >= nv.points then n = i end end
  return n
end

local function nouvelle_partie()
  x, cible = L / 2, L / 2
  objets, eclats = {}, {}
  score, vies, niv = 0, 3, 1
  etat = "jeu"
  prochain, avant = temps.ms() + 600, temps.ms()
  annonce = { texte = niveaux[1].nom, fin = temps.ms() + 2000 }
  temps.rapide(true)
end

local function eclat(px, py, c)
  for i = 1, 10 do
    local a = math.random() * 2 * math.pi
    local v = math.random(60, 160)
    eclats[#eclats + 1] = { x = px, y = py, vx = math.cos(a) * v, vy = math.sin(a) * v, vie = 0.6, c = c }
  end
end

local function apparition()
  local nv = niveaux[niv]
  local r = math.random(100)
  local o = { x = math.random(24, L - 24), y = -30, vy = nv.vitesse * (0.8 + math.random() * 0.4) }
  if r <= nv.rochers then o.genre, o.img, o.vy = "rocher", rocher, o.vy * 1.15
  elseif r <= nv.rochers + 8 then o.genre, o.img = "bleue", bleue
  else o.genre, o.img = "etoile", etoile end
  o.balance = math.random() * 6
  objets[#objets + 1] = o
end

local function perdu()
  etat = "fini"
  temps.rapide(false)
  if score > record then record = score; reglage.ecrire("record", record) end
  son.bip(220, 400)
end

-- ---------- boucle du jeu ----------
function f:animer()
  if etat ~= "jeu" then return false end
  local t = temps.ms()
  local dt = math.min((t - avant) / 1000, 0.05)
  avant = t
  x = x + (cible - x) * math.min(1, dt * 12)          -- le farfadet glisse vers la souris
  if t >= prochain then apparition(); prochain = t + niveaux[niv].apparition end
  for i = #objets, 1, -1 do
    local o = objets[i]
    o.y = o.y + o.vy * dt
    o.balance = o.balance + dt * 3
    local ox = o.x + math.sin(o.balance) * 6
    if o.y > H - 70 and o.y < H - 30 and math.abs(ox - x) < 30 then   -- dans le panier
      table.remove(objets, i)
      if o.genre == "rocher" then
        vies = vies - 1
        eclat(ox, o.y, rvb(170, 170, 190))
        son.bip(140, 160)
        if vies <= 0 then perdu() return true end
      else
        local gain = o.genre == "bleue" and 5 or 1
        score = score + gain
        eclat(ox, o.y, o.genre == "bleue" and rvb(120, 200, 255) or rvb(255, 210, 80))
        son.bip(o.genre == "bleue" and 1568 or 1046, 60)
        local n = niveau_pour(score)
        if n > niv then
          niv = n
          annonce = { texte = "Niveau " .. niv .. " : " .. niveaux[niv].nom, fin = t + 2200 }
          son.bip(1318, 200)
        end
      end
    elseif o.y > H + 30 then
      table.remove(objets, i)
    end
  end
  for i = #eclats, 1, -1 do
    local e = eclats[i]
    e.x, e.y, e.vy, e.vie = e.x + e.vx * dt, e.y + e.vy * dt, e.vy + 300 * dt, e.vie - dt
    if e.vie <= 0 then table.remove(eclats, i) end
  end
  return true
end

-- ---------- dessin ----------
local blanc, ombre = rvb(255, 255, 255), rvb(0, 0, 0, 120)
local function texte_ombre(px, py, s, police, c)
  dessin.texte(px + 2, py + 2, s, ombre, police)
  dessin.texte(px, py, s, c or blanc, police)
end
local function centre(py, s, police, c)
  dessin.texte_centre(2, py + 2, L, s, ombre, police)
  dessin.texte_centre(0, py, L, s, c or blanc, police)
end

function f:dessiner()
  dessin.image(fond, 0, 0)
  if etat == "titre" then
    dessin.image(heros, L / 2 - 28, H - 100)
    centre(120, "Attrape les étoiles", "titre", rvb(255, 214, 90))
    centre(180, "Déplacez le farfadet avec la souris (ou les flèches).", "grasse")
    centre(206, "Étoile dorée : 1 point, étoile bleue : 5 points. Évitez les rochers !")
    centre(250, "Cliquez pour commencer", "titre", rvb(255, 214, 90))
    if record > 0 then centre(290, "Record : " .. record .. " points", "petite") end
    return
  end
  for _, o in ipairs(objets) do
    dessin.image(o.img, o.x + math.sin(o.balance) * 6 - 20, o.y - 20)
  end
  for _, e in ipairs(eclats) do
    dessin.cercle(e.x, e.y, 2 + e.vie * 4, e.c)
  end
  dessin.image(heros, x - 28, H - 66)
  texte_ombre(16, 10, tostring(score), "enorme")
  texte_ombre(16, 52, score > 1 and "points" or "point", "petite", rvb(220, 220, 255))
  texte_ombre(16, 70, "Niveau " .. niv, "petite", rvb(220, 220, 255))
  for i = 1, vies do dessin.image(coeur, L - 20 - i * 26, 16) end
  if annonce and temps.ms() < annonce.fin and etat == "jeu" then centre(150, annonce.texte, "titre", rvb(255, 214, 90)) end
  if etat == "fini" then
    dessin.rect(0, 0, L, H, rvb(0, 0, 0, 110))
    centre(130, "Partie terminée", "titre")
    centre(190, score .. (score > 1 and " points" or " point") .. "  —  record : " .. record, "grande")
    centre(240, "Cliquez pour rejouer", "grasse", rvb(255, 214, 90))
  end
end

-- ---------- souris et clavier ----------
function f:souris(evt, sx, sy)
  if evt == "deplace" then cible = math.max(28, math.min(L - 28, sx)) end
  if evt == "appui" and etat ~= "jeu" then nouvelle_partie() cible = sx return true end
end

function f:clavier(t)
  if etat ~= "jeu" then
    if t.touche == "entree" or t.touche == "espace" then nouvelle_partie() return true end
    return
  end
  if t.touche == "gauche" then cible = math.max(28, cible - 48) end
  if t.touche == "droite" then cible = math.min(L - 28, cible + 48) end
end

function f:fermeture()
  temps.rapide(false)
  return true
end

etat = "titre"
x, cible = L / 2, L / 2
objets, eclats = {}, {}
