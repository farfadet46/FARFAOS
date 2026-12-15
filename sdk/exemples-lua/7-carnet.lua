-- @nom: Carnet d'adresses
-- @id: carnet
-- @version: 1.0
-- @auteur: FarfaOS
-- @categorie: bureautique
-- @description: Un carnet de contacts enregistré en JSON, exportable dans Documents.

-- Le carnet est une table Lua : { { nom = "...", telephone = "...", courriel = "..." }, ... }
-- json.ecrire la transforme en texte JSON, json.lire fait l'inverse.

local f = fenetre.ouvrir("Carnet d'adresses", 520, 420)
f:limites(380, 260)
f:menus{ { "Fichier", { "Nouveau contact\tCtrl+N", 1 }, { "-" }, { "Exporter en JSON...", 2 }, { "Importer un JSON...", 3 } } }

local carnet = {}
local choisi, survol = 0, 0

local function charger()
  local texte = fichier.lire("donnees", "carnet.json")
  if not texte then return end
  local t, err = json.lire(texte)
  if t then carnet = t else notification("Carnet abîmé : " .. err) end
end
local function enregistrer()
  fichier.ecrire("donnees", "carnet.json", json.ecrire(carnet, 2))
end
charger()

-- trois questions à la suite : nom, téléphone, courriel
local function nouveau()
  f:saisie("Nouveau contact", "Nom :", "", function(nom)
    if not nom or nom == "" then return end
    f:saisie("Nouveau contact", "Téléphone de " .. nom .. " :", "", function(tel)
      f:saisie("Nouveau contact", "Courriel de " .. nom .. " :", "", function(mel)
        carnet[#carnet + 1] = { nom = nom, telephone = tel or "", courriel = mel or "" }
        table.sort(carnet, function(a, b) return a.nom:lower() < b.nom:lower() end)
        enregistrer()
        f:redessiner()
      end)
    end)
  end)
end

local function exporter()
  f:choisir_fichier({ enregistrer = true, nom = "carnet.json" }, function(dossier, nom)
    if dossier then
      fichier.ecrire(dossier, nom, json.ecrire(carnet, 2))
      notification("Carnet exporté : " .. nom)
    end
  end)
end

local function importer()
  f:choisir_fichier({}, function(dossier, nom)
    if not dossier then return end
    local t, err = json.lire(fichier.lire(dossier, nom) or "")
    if not t then f:message("Importer", err, "ok") return end
    local n = 0
    for _, c in ipairs(t) do                    -- on garde ce qui ressemble à un contact
      if type(c) == "table" and type(c.nom) == "string" then
        carnet[#carnet + 1] = { nom = c.nom, telephone = tostring(c.telephone or ""), courriel = tostring(c.courriel or "") }
        n = n + 1
      end
    end
    enregistrer()
    notification(n .. " contact(s) importé(s)")
    f:redessiner()
  end)
end

function f:menu(id)
  if id == 1 then nouveau() elseif id == 2 then exporter() elseif id == 3 then importer() end
end

local function ligne_sous(y)
  local i = (y - 60) // 44 + 1
  if y >= 60 and carnet[i] then return i end
end

function f:dessiner()
  local t = theme()
  local l, h = f:taille()
  dessin.fond(t.fond)
  dessin.texte(16, 16, #carnet .. " contact" .. (#carnet > 1 and "s" or ""), t.texte, "titre")
  dessin.bouton(l - 136, 14, 120, 32, "Nouveau", "accent")
  if #carnet == 0 then
    dessin.texte(16, 70, "Le carnet est vide : cliquez sur Nouveau.", t.texte3)
  end
  for i, c in ipairs(carnet) do
    local y = 60 + (i - 1) * 44
    if y > h - 50 then break end
    if i == choisi then dessin.rect_arrondi(10, y, l - 20, 40, 6, t.selection)
    elseif i == survol then dessin.rect_arrondi(10, y, l - 20, 40, 6, t.survol) end
    dessin.texte_tronque(20, y + 4, c.nom, l - 40, t.texte, "grasse")
    dessin.texte_tronque(20, y + 22, c.telephone .. "   " .. c.courriel, l - 40, t.texte2, "petite")
  end
  dessin.texte(16, h - 24, "Clic droit : copier ou supprimer.  Fichier > Exporter : le carnet en JSON.", t.texte3, "petite")
end

function f:souris(evt, x, y)
  local l = f:taille()
  if evt == "appui" and y >= 14 and y < 46 and x >= l - 136 then nouveau() return end
  if evt == "appui" then choisi = ligne_sous(y) or 0 return true end
  if evt == "deplace" then
    local s = ligne_sous(y) or 0
    if s ~= survol then survol = s return true end
  end
  if evt == "droit" then
    local i = ligne_sous(y)
    if not i then return end
    f:menu_contextuel(x, y, { { "Copier en JSON", 1 }, { "Supprimer", 2 } }, function(c)
      if c == 1 then presse_papiers.copier(json.ecrire(carnet[i], 2))
      elseif c == 2 then table.remove(carnet, i) choisi = 0 enregistrer() end
      f:redessiner()
    end)
  end
end

function f:clavier(t)
  if t.ctrl and t.touche == "n" then nouveau() end
end
