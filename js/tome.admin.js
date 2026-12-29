(function ($) {
  Backdrop.behaviors.tomeGenerationStatus = {
    attach: function (context) {
      var $form = $('form#tome-admin-form', context).once('tome-generation-status');

      $form.on('click', 'input[name="op"]', function () {
        $form.data('tome-generate-clicked', $(this).val() === Backdrop.t('Generate static site'));
        window.setTimeout(function () {
          if (!$form.data('tome-generating')) {
            $form.data('tome-generate-clicked', false);
          }
        }, 0);
      });

      $form.on('submit', function (event) {
        if (!$form.data('tome-generate-clicked')) {
          return;
        }

        // Prevent accidental duplicate generation submissions.
        if ($form.data('tome-generating')) {
          event.preventDefault();
          return;
        }
        $form.data('tome-generating', true);
        event.preventDefault();

        var $status = $('<div class="messages status" role="status" aria-live="polite"></div>')
          .text(Backdrop.t('Tome is generating the static site. This may take some time. Please wait.'));
        var $actions = $form.find('.form-actions').first();
        if ($actions.length) {
          $actions.before($status);
        }
        else {
          $form.prepend($status);
        }

        // A programmatic form submission does not include the clicked button.
        // Add its value so Backdrop Form API invokes the generation handler.
        $('<input type="hidden" name="op" />')
          .val(Backdrop.t('Generate static site'))
          .appendTo($form);
        $form.find(':submit').prop('disabled', true);

        // Allow the status message to paint before the long-running request starts.
        window.setTimeout(function () {
          $form.get(0).submit();
        }, 100);
      });
    }
  };
})(jQuery);
