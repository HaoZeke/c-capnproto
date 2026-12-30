;; Batch export org-mode files to RST for Sphinx.
;; Usage (repo root): emacs --batch -l docs/export.el
;; Org under docs/orgmode/ is the source. RST under docs/source/ is generated.
(require 'package)
(add-to-list 'package-archives '("melpa" . "https://melpa.org/packages/") t)
(package-initialize)

(unless (package-installed-p 'ox-rst)
  (package-refresh-contents)
  (package-install 'ox-rst))

(require 'ox-rst)
(require 'ox-publish)

;; ox-rst 2025-04 calls Org 9.7 element helpers. Ubuntu emacs-nox is 29/9.6.
(require 'org-element)
(unless (fboundp 'org-element-type-p)
  (defun org-element-type-p (node types)
    (memq (org-element-type node)
          (if (listp types) types (list types)))))
(unless (fboundp 'org-element-parent)
  (defun org-element-parent (node)
    (org-element-property :parent node)))
(unless (fboundp 'org-element-begin)
  (defun org-element-begin (node)
    (org-element-property :begin node)))
(unless (fboundp 'org-element-extract)
  (defun org-element-extract (node)
    (org-element-extract-element node)))
(unless (fboundp 'org-element-parent-element)
  (defun org-element-parent-element (node)
    (let ((parent (org-element-property :parent node)))
      (while (and parent
                  (not (memq (org-element-type parent)
                             org-element-all-elements)))
        (setq parent (org-element-property :parent parent)))
      parent)))
;; ox-rst passes a type symbol. Org 9.6 wants a list. Org 9.7 accepts both.
(advice-add 'org-element-lineage :filter-args
            (lambda (args)
              (when (and (cdr args) (symbolp (nth 1 args)))
                (setcar (cdr args) (list (nth 1 args))))
              args))

(setq org-export-with-section-numbers nil)
(setq org-export-with-toc nil)
(setq org-export-with-author nil)
(setq org-export-with-timestamps nil)
(setq org-rst-headline-underline ?-)

;; A same-directory file: link to another org page is a Sphinx document.
;; The default ox-rst href points at page.rst, which the HTML build does not publish.
(defun c-capnproto-rst-doc-link (link desc _info)
  "Export LINK to a sibling org page as a Sphinx :doc: role, or nil."
  (let* ((type (org-element-property :type link))
         (raw (or (org-element-property :path link) ""))
         (ext (downcase (or (file-name-extension raw) ""))))
    (when (and (string= type "file")
               (member ext '("org" "rst"))
               (not (org-element-property :search-option link))
               (not (file-name-absolute-p raw))
               (not (string-match-p "/" raw)))
      (let ((doc (file-name-sans-extension (file-name-nondirectory raw)))
            (text (and (stringp desc) (org-string-nw-p (org-trim desc)))))
        (if text
            (format ":doc:`%s <%s>`" text doc)
          (format ":doc:`%s`" doc))))))

(advice-add 'org-rst-link :around
            (lambda (orig link desc info)
              (or (c-capnproto-rst-doc-link link desc info)
                  (funcall orig link desc info))))

(setq org-publish-project-alist
      '(("c-capnproto-rst"
         :base-directory "./docs/orgmode/"
         :base-extension "org"
         :publishing-directory "./docs/source/"
         :publishing-function org-rst-publish-to-rst
         :recursive t
         :headline-levels 4
         :with-toc nil
         :section-numbers nil
         :with-author nil)))

(org-publish "c-capnproto-rst" t)
