const x = [2, 3];
const out = [[1, , ...x].length, [1, , ...x].join(), [, ...x, 4].length, [1, , , ...x, 5, 6].join(),
             1 in [1, , ...x], 0 in [, ...x], [...x, , ].length].join("|");
const y = [...x, , , 7, , ];
const out2 = [y.length, y.join(), 2 in y, 3 in y, 4 in y].join("|");
if (out !== "4|1,,2,3|4|1,,,2,3,5,6|false|false|3" || out2 !== "6|2,3,,,7,|false|false|true")
    throw Error("spreadholes: " + out + " " + out2);
print("spreadholes OK");
