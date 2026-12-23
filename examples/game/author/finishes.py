# SPDX-License-Identifier: MIT
"""Materials shared by the props and the clerk. Colours are linear. Tiles are in metres."""
from kit import material

# Metals.
material('Night Shift brass', (.90, .60, .235), maps='brass', tile=.22, metal=1, rough=.74)
material('Night Shift key brass', (.96, .67, .28), maps='brass', tile=.13, metal=1, rough=.68)
material('Night Shift aged brass', (.42, .235, .080), maps='brass', tile=.16, metal=1, rough=1.15)
material('Night Shift cast iron', (.026, .027, .029), maps='iron', tile=.11, metal=.35, rough=.95, normal=.9)
material('Night Shift worn edge', (.46, .34, .20), maps='brass', tile=.1, metal=1, rough=1.1)
material('Night Shift blued steel', (.16, .19, .22), rough=.3, metal=1)
# Paint, glass and glaze.
material('Night Shift black lacquer', (.008, .008, .010), rough=.09)
material('Night Shift red enamel', (.26, .006, .007), rough=.16)
material('Night Shift green enamel', (.012, .20, .07), rough=.2)
material('Night Shift ivory enamel', (.80, .74, .62), rough=.26)
material('Night Shift porcelain', (1, 1, 1), maps='porcelain', tile=.30, rough=.24, normal=.7)
material('Night Shift visor glass', (.004, .005, .007), rough=.07)
material('Night Shift lens', (.007, .012, .02), rough=.06)
material('Night Shift rubber', (.018, .017, .016), rough=.75)
material('Night Shift shadow', (.004, .004, .004), rough=.9)
# Cloth, leather, paper and wood.
material('Night Shift navy wool', (.0010, .0100, .0540), maps='wool', tile=.056, rough=.95, normal=1.1)
material('Night Shift red felt', (.25, .010, .013), maps='wool', tile=.075, rough=.92, normal=.55)
material('Night Shift ivory wool', (.86, .77, .60), maps='wool', tile=.075, rough=.92, normal=.6)
material('Night Shift gold braid', (.80, .50, .16), maps='wool', tile=.016, rough=.42, metal=.8, normal=.8)
material('Night Shift silk', (.215, .006, .008), maps='wool', tile=.022, rough=.66, normal=.45)
material('Night Shift oxblood leather', (.125, .022, .014), maps='leather', tile=.10, rough=1., normal=.8)
material('Night Shift saddle leather', (.17, .062, .026), maps='leather', tile=.13, rough=.95, normal=.8)
material('Night Shift boot leather', (.020, .017, .016), maps='leather', tile=.14, rough=.7, normal=.6)
material('Night Shift glove leather', (.72, .665, .56), maps='leather', tile=.085, rough=1.15, normal=.7)
material('Night Shift thread', (.62, .47, .27), rough=.7)
material('Night Shift parcel paper', (.62, .40, .215), maps='paper', tile=.30, rough=.84, normal=1.)
material('Night Shift twine', (.60, .43, .235), maps='wool', tile=.030, rough=.86, normal=1.)
material('Night Shift walnut', (1.35, 1.2, 1.1), maps='walnut', tile=.55, rough=1.)
material('Night Shift horsehair', (.032, .017, .011), rough=.5)
# Prints use their own UVs.
material('Night Shift ticket print', (.95, .92, .86), picture='ticket.jpg', rough=.72)
material('Night Shift stamp print', (1, 1, 1), picture='stamp.jpg', rough=.7)
material('Night Shift security feed', (1, 1, 1), rough=.3, picture='stamp.jpg')
material('Night Shift iris', (1, 1, 1), picture='iris.jpg', orm='iris-orm.png', rough=1., glow=(.03, .62, .74))
# Lit glass. The game adds the colour of the signal.
material('Night Shift lamp glass', (.03, .028, .026), rough=1., orm='glass-orm.png', glow=(.03, .03, .03))
material('Night Shift red glass', (.20, .004, .003), rough=1., orm='glass-orm.png', glow=(2.3, .050, .016))
material('Night Shift green glass', (.003, .15, .035), rough=1., orm='glass-orm.png', glow=(.03, 1.9, .34))
material('Night Shift amber glow', (.87, .62, .3), rough=.32, glow=(3.2, 1.4, .4))
material('Night Shift eye light', (.05, .35, .34), rough=.3, glow=(.16, 1.9, 1.85))
material('Night Shift tally light', (.3, .03, .02), rough=.3, glow=(5., .3, .1))
