-- @nom: Attrape les étoiles
-- @id: attrape-etoiles
-- @version: 1.1
-- @auteur: FarfaOS
-- @categorie: jeux
-- @description: Le farfadet attrape les étoiles qui tombent et évite les rochers. Exemple de jeu avec des ressources.
-- @icone: icone.png
-- @ressources: ressources

-- Les images, les sons, la musique et la liste des niveaux sont rangés dans l'application
-- (dossier « ressources ») : ressource.image("images/fond.png") les lit, où qu'elle soit installée.
-- Le jeu montre aussi le « kit jeux » : touches maintenues (clavier.enfoncee), sons mélangés
-- (son.charger, s:jouer), musique en boucle (son.musique), sprites tournés et retournés
-- (dessin.sprite), dessin dans une image (img:dessiner) et grand texte (dessin.grand_texte).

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

local function snd(nom)
  local s, err = son.charger(nom)
  if not s then print(err) end                -- sans carte son, le jeu marche quand même
  return s
end
local sons = { attrape = snd("sons/attrape.wav"), bonus = snd("sons/bonus.wav"), choc = snd("sons/choc.wav"),
               niveau = snd("sons/niveau.wav"), perdu = snd("sons/perdu.wav") }
local function joue(nom, volume) if sons[nom] then sons[nom]:jouer(volume or 80) end end

-- décor préparé une fois : l'image de fond, plus des étoiles scintillantes dessinées dedans
local decor = image.creer(L, H)
decor:dessiner(function()
  dessin.image(fond, 0, 0)
  for i = 1, 40 do
    local x, y = math.random(0, L), math.random(0, 220)
    dessin.cercle(x, y, 2, rvb(255, 255, 255, 60))
    dessin.cercle(x, y, 1, rvb(255, 255, 230))
  end
end)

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
local x, cible, regard        -- position du farfadet (centre), position visée, sens (1 ou -1)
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
  x, cible, regard = L / 2, L / 2, 1
  objets, eclats = {}, {}
  score, vies, niv = 0, 3, 1
  etat = "jeu"
  prochain, avant = temps.ms() + 600, temps.ms()
  annonce = { texte = niveaux[1].nom, fin = temps.ms() + 2000 }
  temps.rapide(true)
  son.musique("sons/musique.mp3", true, 45)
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
  o.angle, o.tourne = math.random(0, 359), math.random(-120, 120)   -- les étoiles tournent en tombant
  objets[#objets + 1] = o
end

local function perdu()
  etat = "fini"
  temps.rapide(false)
  if score > record then record = score; reglage.ecrire("record", record) end
  son.arreter_musique()
  joue("perdu", 90)
end

-- ---------- boucle du jeu ----------
function f:animer()
  if etat ~= "jeu" then return false end
  local t = temps.ms()
  local dt = math.min((t - avant) / 1000, 0.05)
  avant = t
  -- flèches (ou Q et D) maintenues : le farfadet court ; sinon il glisse vers la souris
  local vx = 0
  if clavier.enfoncee("gauche", "q") then vx = -1 end
  if clavier.enfoncee("droite", "d") then vx = vx + 1 end
  local avant_x = x
  if vx ~= 0 then
    x = math.max(28, math.min(L - 28, x + vx * 380 * dt))
    cible = x
  else
    x = x + (cible - x) * math.min(1, dt * 12)
  end
  if x - avant_x > 0.5 then regard = 1 elseif x - avant_x < -0.5 then regard = -1 end
  if t >= prochain then apparition(); prochain = t + niveaux[niv].apparition end
  for i = #objets, 1, -1 do
    local o = objets[i]
    o.y = o.y + o.vy * dt
    o.balance = o.balance + dt * 3
    o.angle = o.angle + o.tourne * dt
    local ox = o.x + math.sin(o.balance) * 6
    if o.y > H - 70 and o.y < H - 30 and math.abs(ox - x) < 30 then   -- dans le panier
      table.remove(objets, i)
      if o.genre == "rocher" then
        vies = vies - 1
        eclat(ox, o.y, rvb(170, 170, 190))
        joue("choc", 100)
        if vies <= 0 then perdu() return true end
      else
        local gain = o.genre == "bleue" and 5 or 1
        score = score + gain
        eclat(ox, o.y, o.genre == "bleue" and rvb(120, 200, 255) or rvb(255, 210, 80))
        joue(o.genre == "bleue" and "bonus" or "attrape", 70)
        local n = niveau_pour(score)
        if n > niv then
          niv = n
          annonce = { texte = "Niveau " .. niv .. " : " .. niveaux[niv].nom, fin = t + 2200 }
          joue("niveau", 80)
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
  dessin.image(decor, 0, 0)
  if etat == "titre" then
    dessin.sprite(heros, L / 2 - 42, H - 100, { echelle = 1.5, lisse = true })    -- farfadet agrandi
    dessin.grand_texte_centre(3, 83, L, "Attrape les étoiles", 46, rvb(0, 0, 0, 120), "serif gras")
    dessin.grand_texte_centre(0, 80, L, "Attrape les étoiles", 46, rvb(255, 214, 90), "serif gras")
    centre(180, "Déplacez le farfadet avec les flèches (ou la souris).", "grasse")
    centre(206, "Étoile dorée : 1 point, étoile bleue : 5 points. Évitez les rochers !")
    centre(250, "Cliquez pour commencer", "titre", rvb(255, 214, 90))
    if record > 0 then centre(278, "Record : " .. record .. (record > 1 and " points" or " point"), "petite") end
    return
  end
  for _, o in ipairs(objets) do
    local a = o.genre == "rocher" and 0 or o.angle
    dessin.sprite(o.img, o.x + math.sin(o.balance) * 6 - 20, o.y - 20, { angle = a, lisse = true })
  end
  for _, e in ipairs(eclats) do
    dessin.cercle(e.x, e.y, 2 + e.vie * 4, e.c)
  end
  dessin.sprite(heros, x - 28, H - 66, { miroir = regard < 0 and "h" or nil })   -- regarde où il va
  texte_ombre(16, 10, tostring(score), "enorme")
  texte_ombre(16, 52, score > 1 and "points" or "point", "petite", rvb(220, 220, 255))
  texte_ombre(16, 70, "Niveau " .. niv, "petite", rvb(220, 220, 255))
  for i = 1, vies do dessin.image(coeur, L - 20 - i * 26, 16) end
  if annonce and temps.ms() < annonce.fin and etat == "jeu" then centre(150, annonce.texte, "titre", rvb(255, 214, 90)) end
  if etat == "fini" then
    dessin.rect(0, 0, L, H, rvb(0, 0, 0, 110))
    dessin.grand_texte_centre(0, 110, L, "Partie terminée", 44, blanc, "sans gras")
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
  end
end

function f:fermeture()
  temps.rapide(false)                        -- les sons s'arrêtent tout seuls à la fermeture
  return true
end

etat = "titre"
x, cible, regard = L / 2, L / 2, 1
objets, eclats = {}, {}
